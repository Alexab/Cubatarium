#include "App/Application.h"

#include "App/ApplicationActionLifetime.h"
#include "App/Core.h"
#include "App/Diagnostics/FramePerfMonitor.h"
#include "App/QA/ApplicationNativeQa.h"
#include "App/StoredApplicationActions.h"
#include "App/WorldOperationRunner.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Core/Platform/Log.h"
#include "Core/StallTimer.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Player/User.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Stats/CreatureVitals.h"
#include "Creatures/Visual/WornEquipmentDrawer.h"
#include "Game/GameSession.h"
#include "Game/ModePolicy.h"
#include "Gui/Cache/CreatureIconCache.h"
#include "Gui/Cache/InventoryIconService.h"
#include "Gui/Cache/ItemIconCache.h"
#include "Gui/Cache/ObjectIconCache.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiIconSource.h"
#include "Gui/Core/GuiScale.h"
#include "Gui/Interfaces/IUGuiClipboard.h"
#include "Gui/Preview/ContentPreviewRenderer.h"
#include "Gui/Preview/CreaturePreviewRenderer.h"
#include "Gui/Preview/ItemLabSceneRenderer.h"
#include "Gui/Preview/ItemPreviewRenderer.h"
#include "Gui/Screens/ItemLabScreen.h"
#include "Gui/Screens/WorldProgressScreen.h"
#include "Render/Camera/Camera.h"
#include "Render/Camera/CameraPerspective.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Engine/TextRenderer.h"
#include "Render/Engine/ViewEngine.h"
#include "World/Core/World.h"
#include "World/Core/WorldLoadDiagnostics.h"
#include "World/Core/WorldOwnedCallbacks.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Items/WorldItemSystem.h"
#include "World/View/WorldViewSettings.h"
#include "WorldGen/Core/WorldGenPack.h"
#include "WorldGen/Core/WorldGenRefs.h"
#include "WorldGen/Features/ObjectFeatureConfig.h"
#ifdef __ANDROID__
#include "App/Platform/TouchInputBridge.h"
#else
#include "App/Platform/WindowManager.h"
#include <GLFW/glfw3.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>

namespace cutum
{

namespace
{

#ifndef __ANDROID__
UWindowManager *GetWindowManager(GLFWwindow *window)
{
  if (!window)
  {
    return nullptr;
  }
  return static_cast<UWindowManager *>(glfwGetWindowUserPointer(window));
}

class UGlfwClipboard : public IUGuiClipboard
{
public:
  explicit UGlfwClipboard(GLFWwindow *window) : Window(window) {}

  std::string GetString() const override
  {
    if (!Window)
    {
      return {};
    }
    const char *text = glfwGetClipboardString(Window);
    return text ? std::string(text) : std::string{};
  }

  void SetString(const std::string &text) override
  {
    if (Window)
    {
      glfwSetClipboardString(Window, text.c_str());
    }
  }

private:
  GLFWwindow *Window;
};
#else
class UNullClipboard : public IUGuiClipboard
{
public:
  std::string GetString() const override { return {}; }
  void SetString(const std::string &) override {}
};
#endif

} // namespace

UApplication::UApplication(
    std::shared_ptr<UCore> core, std::shared_ptr<UWorld> world,
    std::shared_ptr<UGeometryEngine> geometry,
    std::shared_ptr<UViewEngine> views,
    std::shared_ptr<UTextRenderer> text_renderer,
    std::shared_ptr<UShaderManager> shader_manager,
    std::shared_ptr<UBlockDefinitionStorage> block_definitions)
    : ScreenNav(this), Core(std::move(core)), World(std::move(world)),
      Geometry(std::move(geometry)), Views(std::move(views)),
      TextRenderer(std::move(text_renderer)),
      ShaderManager(std::move(shader_manager)),
      BlockDefinitions(std::move(block_definitions))
{
  GuiContext = std::make_unique<UGuiContext>();
  GameSession = std::make_unique<UGameSession>(this, World);
  if (World)
  {
    World->SetOnBlockRegistryChanged(ApplicationBlockCatalogCallback{this});
    World->SetOnCreatureCatalogChanged(
        ApplicationCreatureCatalogCallback{this});
  }
}

UApplication::~UApplication() { PrepareForShutdown(); }

void UApplication::PrepareForShutdown()
{
  CubatariumSetSuppressErrorDialogs(true);
  WorldOpRunner.reset();
  IconSource.reset();
  if (World)
  {
    World->PrepareForShutdown();
    World->SetOnBlockRegistryChanged({});
    World->SetOnCreatureCatalogChanged({});
  }
}

void UApplication::InitializePreviewAndIconRenderers()
{
  if (!Core || !BlockDefinitions || !ShaderManager)
  {
    return;
  }
  auto textures = Core->GetTextureCubeStorage();
  std::shared_ptr<UCreaturePreviewRenderer> creaturePreview;
  if (World)
  {
    creaturePreview = UCreaturePreviewRenderer::Create(
        World->GetCreatureDefinitionStorage(),
        World->GetSkinDefinitionStorage(), Core->GetCreatureTextureStorage(),
        ShaderManager);
    if (auto items = Core->GetItemDefinitionStorage())
    {
      creaturePreview->SetItemDefinitions(items.get());
    }
    if (!creaturePreview->Initialize())
    {
      creaturePreview.reset();
    }
  }
  CreaturePreviewRenderer = creaturePreview;

  std::shared_ptr<UItemPreviewRenderer> itemPreview =
      UItemPreviewRenderer::Create(Core->GetItemDefinitionStorage(),
                                   ShaderManager);
  if (!itemPreview->Initialize())
  {
    itemPreview.reset();
  }

  auto iconService = UInventoryIconService::Create();
  if (!iconService->Initialize())
  {
    iconService.reset();
  }
  auto objectCache = std::make_unique<UObjectIconCache>(
      Core->GetObjectLibrary(), textures, BlockDefinitions, ShaderManager,
      iconService);
  if (objectCache->Initialize())
  {
    std::unique_ptr<UCreatureIconCache> creatureCache;
    if (creaturePreview)
    {
      creatureCache =
          std::make_unique<UCreatureIconCache>(creaturePreview, iconService);
      if (!creatureCache->Initialize())
      {
        creatureCache.reset();
      }
    }
    IconSource = std::make_unique<UGuiIconSource>(
        textures, std::move(objectCache), std::move(creatureCache),
        std::make_unique<UItemIconCache>(Core->GetItemDefinitionStorage(),
                                         iconService, itemPreview));
  }
  auto previewRenderer = std::make_unique<UContentPreviewRenderer>(
      Core->GetObjectLibrary(), textures, BlockDefinitions, ShaderManager,
      creaturePreview, itemPreview);
  if (previewRenderer->Initialize())
  {
    ContentPreviewRenderer = std::move(previewRenderer);
  }
  FpViewmodel.Initialize(Core->GetItemDefinitionStorage(), BlockDefinitions,
                         Core->GetTextureCubeStorage(),
                         Core->GetCreatureTextureStorage(), ShaderManager);
}

void UApplication::Startup(const std::string &configPath)
{
  StartupOk = false;
  StallStageMark("before-Startup");
  if (Core)
  {
    Core->LoadConfig(configPath);
    StallStageMark("Startup.LoadConfig");
    Ui = Core->GetUiSettings();
    if (auto defs = Core->GetBlockDefinitionStorage())
    {
      BlockDefinitions = defs;
    }
  }
  if (Geometry)
  {
    Geometry->SetShowHud(Ui.LegacyHud);
    Geometry->SetShowPerformance(Ui.ShowPerformance);
  }
  if (!GuiContext->Initialize(ShaderManager, TextRenderer))
  {
    CubatariumLogError("App", "GuiContext init failed (shaders/GUI)");
    return;
  }
#ifndef __ANDROID__
  if (Window && !Clipboard)
  {
    Clipboard = std::make_unique<UGlfwClipboard>(Window);
    GuiContext->SetClipboard(Clipboard.get());
  }
#else
  if (!Clipboard)
  {
    Clipboard = std::make_unique<UNullClipboard>();
    GuiContext->SetClipboard(Clipboard.get());
  }
#endif
  if (!GuiContext->SetLanguage(Ui.Language))
  {
    CubatariumLogInfo("App", "Russian glyphs unavailable, using English");
  }
  if (Window)
  {
#ifndef __ANDROID__
    int fbW = 0;
    int fbH = 0;
    glfwGetFramebufferSize(Window, &fbW, &fbH);
    if (fbW > 0 && fbH > 0 && TextRenderer)
    {
      TextRenderer->SetWindowSize(fbW, fbH);
    }
    float contentScaleX = 1.f;
    float contentScaleY = 1.f;
    glfwGetWindowContentScale(Window, &contentScaleX, &contentScaleY);
    PlatformUiMetrics platform;
    platform.ContentScaleX = contentScaleX;
    platform.ContentScaleY = contentScaleY;
    UpdateUiScale(fbW > 0 ? fbW : 1280, fbH > 0 ? fbH : 720, platform);
#endif
  }
  StallStageMark("Startup.GuiContext.Initialize");
  if (Core && BlockDefinitions)
  {
    if (!UWorldGenRefs::LoadFromFile("content/worldgen_refs.json"))
    {
      CubatariumLogInfo("App", "worldgen_refs.json not loaded — using legacy "
                               "block name resolution");
    }
    if (!UObjectFeatureConfigStorage::LoadFromFile(
            "content/object_features.json"))
    {
      CubatariumLogInfo(
          "App",
          "object_features.json not loaded — legacy tree placement only");
    }
    if (!UWorldGenPack::LoadPackId("default"))
    {
      CubatariumLogInfo(
          "App", "worldgen pack not loaded — built-in biome defaults only");
    }
    GameSession->InitializeCatalog("content/types.json", *Core);
  }
  StallStageMark("Startup.worldgen+catalog");
  GameSession->RegisterCommands();

  InitializePreviewAndIconRenderers();

  StallStageMark("Startup.renderers+icons");
  State = AppState::MainMenu;
  ShowMainMenu();
  StallStageMark("Startup.ShowMainMenu");
  StartupOk = true;
}

void UApplication::ScheduleEnterGame() { PendingEnterGame = true; }

void UApplication::ScheduleQuit()
{
  PendingQuit = true;
  PendingShutdownSave = HasWorldSession();
}

void UApplication::RequestEnterGame()
{
  if (State == AppState::InGame)
  {
    return;
  }
  if (!WorldSessionActive)
  {
    WorldRunnerRequest request;
    request.op = WorldRunnerOp::EnterGame;
    request.enterGameAfter = true;
    BeginWorldOperation(std::move(request));
    return;
  }
  MainMenuScreen = nullptr;
  GuiContext->SetScreen(nullptr);
  State = AppState::InGame;
  EnterInGameInputState();
}

void UApplication::RequestQuit()
{
  if (GameSession)
  {
    GameSession->SaveCommandHistory();
  }
  QuitRequested = true;
#ifndef __ANDROID__
  if (Window)
  {
    glfwSetWindowShouldClose(Window, GLFW_TRUE);
  }
#endif
}

void UApplication::ShowMainMenu()
{
  WarmupCoordinator.ResetFirstPaintBarrier();
  ScreenNav.ShowMainMenu();
}

void UApplication::SetHotbarCountSetting(int count)
{
  Ui.HotbarCount = std::clamp(count, 1, 4);
  if (Core)
  {
    AppSettingsSnapshot app = Core->GetAppSettings();
    app.Ui = Ui;
    Core->ApplyAppSettings(app);
    Core->SaveConfigFile();
  }
  if (World)
  {
    if (auto user = World->GetCurrentUser())
    {
      World->EnsurePlayerHotbarCount(user, static_cast<size_t>(Ui.HotbarCount));
    }
  }
}

void UApplication::ReturnToMainMenu()
{
  Overlays.CloseOverlay(OverlayId::ItemLab);
  Overlays.SetDeathSpectating(false);
  Overlays.SetDeathOverlayVisible(false);
  ScreenNav.ReturnToMainMenu();
}

void UApplication::ShowSettings() { ScreenNav.ShowSettings(); }
void UApplication::ShowWorldSettings() { ScreenNav.ShowWorldSettings(); }
void UApplication::ShowNewWorld() { ScreenNav.ShowNewWorld(); }
void UApplication::ShowLoadWorld() { ScreenNav.ShowLoadWorld(); }
void UApplication::SaveWorldSessionIfNeeded() { SaveActiveWorldIfNeeded(); }

void UApplication::SaveActiveWorldIfNeeded()
{
  if (!WorldSessionActive || !Core)
  {
    return;
  }
  Core->SaveWorld(World->GetWorldName());
  Core->SaveConfigFile();
}

void UApplication::RefreshBlockCatalog()
{
  if (!GameSession || !Core)
  {
    return;
  }
  if (auto defs = Core->GetBlockDefinitionStorage())
  {
    BlockDefinitions = defs;
  }
  if (!BlockDefinitions)
  {
    return;
  }
  GameSession->ReindexBlockCatalog(*Core);
  if (IconSource)
  {
    IconSource->ClearBlockIconCache();
  }
  if (Overlays.Hud())
  {
    Overlays.Hud()->InvalidateIconCache();
  }
  if (Overlays.Palette())
  {
    Overlays.Palette()->InvalidateGrid();
  }
}

void UApplication::RefreshCreatureCatalog()
{
  if (!GameSession || !Core)
  {
    return;
  }
  if (auto defs = Core->GetBlockDefinitionStorage())
  {
    BlockDefinitions = defs;
  }
  if (!BlockDefinitions)
  {
    return;
  }
  GameSession->ReindexBlockCatalog(*Core);
}

void UApplication::EnterGameAfterWorldChange()
{
  FpViewmodel.ClearHeldVisual();
  WorldSessionActive = true;
  if (Core && World)
  {
    Ui = Core->GetUiSettings();
    if (auto user = World->GetCurrentUser())
    {
      World->EnsurePlayerHotbarCount(user, static_cast<size_t>(Ui.HotbarCount));
    }
    if (Geometry)
    {
      Geometry->SetShowHud(Ui.LegacyHud);
    }
    LogWorldLoadDiag("enter_game_after_world_change", *World);
    if (GameSession)
    {
      GameSession->SyncToWorldGameMode(World->GetGameMode());
      GameSession->SyncToWorldDifficulty(World->GetDifficulty());
    }
  }
  RefreshBlockCatalog();
  ShowInGameHud();
  State = AppState::InGame;
  if (World)
  {
    World->SetEnterSessionPhase(EnterSessionPhase::Done);
    LogWorldLoadDiag("streaming_handoff", *World);
  }
  EnterInGameInputState();
}

void UApplication::ScheduleDeferredMenuAction(std::function<void()> Action)
{
  PendingMenuAction = std::move(Action);
}

void UApplication::RunPendingMenuAction()
{
  if (PendingMenuAction)
  {
    DispatchApplicationAction(PendingMenuAction, *this);
  }
}

void UApplication::SaveIfNeededAndProceed(std::function<void()> proceed)
{
  if (!proceed)
  {
    return;
  }
  ScheduleDeferredMenuAction(std::move(proceed));
}

void UApplication::ScheduleReturnToMainMenu()
{
  SaveIfNeededAndProceed(ApplicationReturnMenuAction{this});
}

void UApplication::ScheduleShowMainMenu()
{
  ScheduleDeferredMenuAction(ApplicationShowMenuAction{this});
}

void UApplication::CloseCreativePalette()
{
  bool closedAny = false;
  if (Overlays.IsOpen(OverlayId::Palette))
  {
    Overlays.CloseOverlay(OverlayId::Palette);
    closedAny = true;
  }
  if (Overlays.IsOpen(OverlayId::WorldGen) && !Ui.DebugTools)
  {
    Overlays.CloseOverlay(OverlayId::WorldGen);
    closedAny = true;
  }
  if (Overlays.IsOpen(OverlayId::ItemLab) && !Ui.DebugTools)
  {
    Overlays.CloseOverlay(OverlayId::ItemLab);
    closedAny = true;
  }
  if (!closedAny)
  {
    return;
  }
  if (GuiContext)
  {
    GuiContext->ClearInputState();
  }
  SyncCursorVisibility();
}

void UApplication::ShowInGameHud()
{
  ProgressScreen = nullptr;
  MainMenuScreen = nullptr;
#ifndef __ANDROID__
  if (Window && !Clipboard)
  {
    Clipboard = std::make_unique<UGlfwClipboard>(Window);
    GuiContext->SetClipboard(Clipboard.get());
  }
#else
  if (!Clipboard)
  {
    Clipboard = std::make_unique<UNullClipboard>();
    GuiContext->SetClipboard(Clipboard.get());
  }
#endif

  GameSession->InitCommandHistory(GetExecutableDirectory() /
                                  "console_history.txt");
  Overlays.BuildAllInGameOverlays(
      *this, *GuiContext, GameSession.get(), World.get(), IconSource.get(),
      ContentPreviewRenderer.get(), CreaturePreviewRenderer.get(), TouchBridge);
  GuiContext->SetScreen(nullptr);
}

void UApplication::BuildWorldGenOverlay()
{
  Overlays.BuildWorldGenOverlay(World.get(), GameSession.get(), *GuiContext,
                                IconSource.get(), ContentPreviewRenderer.get());
}

void UApplication::BuildDeathOverlay()
{
  Overlays.BuildDeathOverlay(*this, *GuiContext);
}

void UApplication::UpdateDeathOverlay()
{
  bool syncCursor = false;
  Overlays.UpdateDeathOverlay(World.get(), syncCursor);
  if (syncCursor)
  {
    SyncCursorVisibility();
  }
}

void UApplication::RespawnPlayerFromDeathScreen()
{
  if (!World || !ModePolicy::AllowsPlayerRespawn(World->GetDifficulty()))
  {
    return;
  }
  World->SetPlayerDead(false);
  World->SetLastDeathCause({});
  glm::vec3 spawn = World->GetSpawnPoint();
  if (auto user = World->GetCurrentUser())
  {
    if (user->GetPersonalSpawnPoint().has_value())
    {
      spawn = *user->GetPersonalSpawnPoint();
    }
    user->SetPosition(spawn);
  }
  if (UCreature *player = World->GetPlayerCreature())
  {
    CreatureVitals &v = player->GetVitals();
    v.FillFull();
    v.fatalWounds = 0;
    player->GetStatusEffects().clear();
    player->SetBodyOrigin(
        glm::vec3(spawn.x, spawn.y - player->GetEyeOffset().y, spawn.z));
    player->GetLocomotion().SetMode(CreatureMovementMode::Walking);
  }
  if (auto camera = World->GetCurrentUserCamera())
  {
    camera->SetFreeMove(false);
    camera->SetPosition(spawn);
    camera->ResetVerticalPhysics();
    camera->SuspendFallThroughUnloadedChunks();
  }
  World->PersistWorldMetadata();
  Overlays.SetDeathSpectating(false);
  Overlays.SetDeathOverlayVisible(false);
  SyncCursorVisibility();
}

void UApplication::SpectateFromDeathScreen()
{
  if (!World)
  {
    return;
  }
  if (UCreature *player = World->GetPlayerCreature())
  {
    player->GetLocomotion().SetMode(CreatureMovementMode::Flying);
  }
  if (auto camera = World->GetCurrentUserCamera())
  {
    camera->SetFreeMove(true);
  }
  Overlays.SetDeathSpectating(true);
  Overlays.SetDeathOverlayVisible(false);
  SyncCursorVisibility();
}

void UApplication::ScheduleReturnFromDeathScreen()
{
  ScheduleReturnToMainMenu();
}

void UApplication::OpenMenuFromGame()
{
  if (State != AppState::InGame || Overlays.IsOpen(OverlayId::Death))
  {
    return;
  }
  ClearGameplayKeyboard();
#if defined(__ANDROID__)
  CancelTouchInput();
#else
  if (auto *wm = GetWindowManager(Window))
  {
    wm->CancelGameplayPointerInteraction();
  }
#endif
  ReturnToMainMenu();
}

bool UApplication::UsesUiPointer() const
{
  return State == AppState::MainMenu || State == AppState::Loading ||
         FreeCursor || Overlays.IsAnyOpen();
}

bool UApplication::BlocksGameMouseLook() const
{
  return State == AppState::InGame && (FreeCursor || Overlays.IsAnyOpen());
}

void UApplication::OnGameplayViewProjectionChanged()
{
  CursorController.OnGameplayViewProjectionChanged(
      Window, TouchBridge, World, State, UsesUiPointer(), Ui);
}

void UApplication::SyncCursorVisibility()
{
  CursorController.SyncCursorVisibility(Window, TouchBridge, World.get(), State,
                                        UsesUiPointer(), Ui);
}

void UApplication::ClearGameplayKeyboard()
{
  CursorController.ClearGameplayKeyboard(World.get(), TouchBridge);
}

void UApplication::HandleWindowFocus(bool focused)
{
  CursorController.HandleWindowFocus(Window, TouchBridge, Core.get(),
                                     World.get(), State, UsesUiPointer(), Ui,
                                     focused);
}

void UApplication::EnterInGameInputState()
{
  FreeCursor = false;
  Overlays.CloseAllInGameOverlays(GameSession.get());
#if defined(__ANDROID__)
  Ui.ControlScheme = ControlScheme::Cubatarium;
#endif
  GuiContext->ClearInputState();
  OnGameplayViewProjectionChanged();
}

void UApplication::RecaptureMouseForLook()
{
  FreeCursor = false;
  EnterInGameInputState();
}

void UApplication::ShowInteractionMessage(const std::string &message,
                                          float seconds)
{
  if (Geometry)
  {
    Geometry->ShowTransientMessage(message, seconds);
  }
}

void UApplication::OpenPlayerWindow(int section)
{
  Overlays.OpenPlayerWindow(World.get(), GameSession.get(), section);
  SyncCursorVisibility();
}

UGuiWidget *UApplication::GetPlayerWindowRoot()
{
  return Overlays.GetPlayerWindowRoot();
}

void UApplication::FinishInventoryPointerGesture(const GuiMouseEvent &event)
{
  DragController.FinishPointerGesture(event, Overlays, GameSession.get(),
                                      World.get());
}

bool UApplication::TryRouteInGameOverlay(const GuiMouseEvent &event,
                                         bool Pressed)
{
  if (Pressed)
  {
    return Overlays.RoutePointerDown(event, GuiContext->GetRenderer());
  }
  const int pointerIndex = Overlays.NormalizePointer(event.PointerId);
  const bool hadGesture =
      Overlays.GetPressedWidget() != nullptr ||
      Overlays.GetCapture(pointerIndex) != OverlayPointerCapture::None ||
      (GameSession && GameSession->IsDragging());
  if (!hadGesture)
  {
    return false;
  }
  FinishInventoryPointerGesture(event);
  return true;
}

void UApplication::NotifyFpSwing(FpSwingKind kind)
{
  FpViewmodel.NotifySwing(World.get(), kind);
}

void UApplication::NotifyFpUseVisual(const std::string &presetId, bool hold)
{
  FpViewmodel.NotifyUseVisual(presetId, hold);
}

void UApplication::ClearFpHeldVisual() { FpViewmodel.ClearHeldVisual(); }
void UApplication::EndFpUseVisual() { FpViewmodel.EndUseVisual(); }

void UApplication::CloseCraftingScreen()
{
  Overlays.CloseOverlay(OverlayId::Crafting);
}

void UApplication::CloseAnvilScreen() { Overlays.CloseOverlay(OverlayId::Anvil); }

void UApplication::CloseWorldGenScreen()
{
  Overlays.CloseOverlay(OverlayId::WorldGen);
}

void UApplication::OpenCraftingScreen()
{
  Overlays.OpenCrafting(World.get());
  SyncCursorVisibility();
}

void UApplication::OpenAnvilScreen()
{
  Overlays.OpenAnvil(World.get());
  SyncCursorVisibility();
}

bool UApplication::OpenChestScreen(const glm::ivec3 &chestPos)
{
  if (!World)
    return false;
  const uint64_t playerId = World->GetControlledCreatureId() != 0
                                ? World->GetControlledCreatureId()
                                : World->GetPlayerCreatureId();
  if (playerId == 0)
    return false;
  if (!Overlays.OpenChest(World.get(), playerId, chestPos))
  {
    ShowInteractionMessage("Chest is in use", 2.f);
    return false;
  }
  SyncCursorVisibility();
  return true;
}

void UApplication::CloseChestScreen()
{
  Overlays.CloseOverlay(OverlayId::Chest, true);
  SyncCursorVisibility();
}

void UApplication::OpenNpcInteractionScreen(uint64_t npcId)
{
  if (!World)
    return;
  const uint64_t playerId = World->GetControlledCreatureId() != 0
                                ? World->GetControlledCreatureId()
                                : World->GetPlayerCreatureId();
  if (playerId == 0 || npcId == 0)
    return;
  Overlays.OpenNpcInteraction(World.get(), playerId, npcId);
  SyncCursorVisibility();
}

void UApplication::CloseNpcInteractionScreen()
{
  Overlays.CloseOverlay(OverlayId::NpcInteraction, true);
  SyncCursorVisibility();
}

void UApplication::ToggleItemLab()
{
  if (State != AppState::InGame || !GuiContext || !World)
  {
    return;
  }
  if (Overlays.IsOpen(OverlayId::ItemLab))
  {
    Overlays.CloseOverlay(OverlayId::ItemLab);
    GuiContext->SetScreen(nullptr);
    SyncCursorVisibility();
    return;
  }
  if (Overlays.IsOpen(OverlayId::Death) || World->IsPlayerDead())
  {
    return;
  }
  if (GameSession)
  {
    GameSession->CancelDrag();
  }
  EnterInGameInputState();
  if (auto *actor = World->GetControlledCreature())
  {
    World->GetItemSystem().CancelCharge(*actor);
  }
  auto screen = std::make_unique<UItemLabScreen>(
      Core->GetItemDefinitionStorage(), ShaderManager,
      std::make_unique<UItemLabSceneRenderer>(
          Core->GetItemDefinitionStorage(), BlockDefinitions,
          Core->GetTextureCubeStorage(), Core->GetCreatureTextureStorage(),
          World->GetCreatureDefinitionStorage(),
          World->GetSkinDefinitionStorage(), ShaderManager));
  auto *next = screen.get();
  GuiContext->SetScreen(std::move(screen));
  Overlays.SetItemLabScreen(next);
  Overlays.SetOpen(OverlayId::ItemLab, true);
  SyncCursorVisibility();
}

void UApplication::UpdateItemLab(double dt)
{
  if (Overlays.IsOpen(OverlayId::ItemLab) &&
      GuiContext->GetScreen() != Overlays.ItemLab())
  {
    Overlays.CloseOverlay(OverlayId::ItemLab);
  }
  if (Overlays.IsOpen(OverlayId::ItemLab))
  {
    GuiContext->Update(dt);
    if (Overlays.ItemLab()->WantsClose())
    {
      ToggleItemLab();
    }
  }
}

void UApplication::TickLoadingState(double dt)
{
  if (WarmupCoordinator.IsPendingFirstWorldPaint() && World)
  {
    WarmupCoordinator.TickFirstPaintBarrier(*World, ProgressSink, dt);
    if (ProgressScreen)
    {
      ProgressScreen->ApplySnapshot(ProgressSink.Get());
    }
    GuiContext->Update(dt);
    SyncCursorVisibility();
    return;
  }
#if defined(__ANDROID__)
  constexpr int kLoadChunkBudget = 4;
#else
  constexpr int kLoadChunkBudget = 16;
#endif
  if (WorldOpRunner)
  {
    WorldOpRunner->AccumulateEnterLoadMs(dt * 1000.0);
    if (WorldOpRunner->IsEnterGameGpuWarmupStage() && World)
    {
      WarmupCoordinator.TickEnterGameGpuWarmup(
          *World, Geometry.get(), *WorldOpRunner, ProgressSink, dt);
    }
    if (WorldOpRunner->Tick(ProgressSink, kLoadChunkBudget))
    {
      OnWorldOperationFinished();
    }
  }
  if (ProgressScreen)
  {
    ProgressScreen->ApplySnapshot(ProgressSink.Get());
  }
  GuiContext->Update(dt);
  SyncCursorVisibility();
}

void UApplication::Update(double dt)
{
  const bool keepJobTrace =
      UFramePerfMonitor::IsEnabled() ||
      UJobStageTrace::VisualBlackTraceEnabled() ||
      !(State == AppState::InGame && World &&
        World->IsFirstRenderedRequiredRingRecorded());
  UJobStageTrace::SetJobTraceEnabled(keepJobTrace);

  AudioBridge.Update(World.get(), dt, State == AppState::InGame);

  if (PendingEnterGame)
  {
    PendingEnterGame = false;
    RequestEnterGame();
  }
  if (PendingQuit)
  {
    PendingQuit = false;
    BeginShutdownOperation(PendingShutdownSave, true);
    return;
  }
  RunPendingMenuAction();
  TickWorldMetadataSave(std::chrono::steady_clock::now());

  if (State == AppState::Loading)
  {
    TickLoadingState(dt);
    return;
  }
  if (State == AppState::MainMenu)
  {
    GuiContext->Update(dt);
  }
  else if (State == AppState::InGame)
  {
    UpdateItemLab(dt);
    bool syncCursor = false;
    if (auto *hud = Overlays.Hud())
    {
      hud->SetInteractivePointer(UsesUiPointer());
    }
    Overlays.UpdateAll(dt, World.get(), Ui, syncCursor);
    if (World)
    {
      while (true)
      {
        const std::string hudMsg = World->ConsumePendingHudMessage();
        if (hudMsg.empty())
          break;
        ShowInteractionMessage(hudMsg, 2.5f);
      }
    }
#ifndef __ANDROID__
    UpdateNativeItemsQa(dt);
#endif
    FpViewmodel.Update(World.get(), dt);
  }
  SyncCursorVisibility();
}

void UApplication::SetViewportInsets(int left, int top, int right, int bottom)
{
  const int newLeft = std::max(0, left);
  const int newTop = std::max(0, top);
  const int newRight = std::max(0, right);
  const int newBottom = std::max(0, bottom);
  constexpr int kInsetHysteresisPx = 16;
  if (newLeft == ViewportInsetLeft && newTop == ViewportInsetTop &&
      newRight == ViewportInsetRight &&
      std::abs(newBottom - ViewportInsetBottom) < kInsetHysteresisPx)
  {
    return;
  }
  ViewportInsetLeft = newLeft;
  ViewportInsetTop = newTop;
  ViewportInsetRight = newRight;
  ViewportInsetBottom = newBottom;
  if (Geometry)
  {
    Geometry->SetOverlayMargins(ViewportInsetLeft + 16, ViewportInsetRight + 16,
                                ViewportInsetTop + 30);
  }
}

void UApplication::SetKeyboardInsetBottom(int bottom)
{
  const int inset = std::max(0, bottom);
  if (KeyboardInsetBottom == inset)
  {
    return;
  }
  KeyboardInsetBottom = inset;
  if (Overlays.Console())
  {
    Overlays.Console()->SetKeyboardInsetBottom(KeyboardInsetBottom);
  }
}

void UApplication::SetUiScale(float scale)
{
  if (Geometry)
  {
    Geometry->SetOverlayUiScale(scale);
  }
  if (std::fabs(scale - UiScale) < 0.01f)
  {
    return;
  }
  UiScale = scale;
  if (GuiContext)
  {
    GuiContext->ApplyUiScale(UiScale);
    Overlays.NotifyAllMetricsChanged(GuiContext->GetMetrics());
  }
#ifdef __ANDROID__
  if (TouchBridge)
  {
    TouchBridge->SetUiScale(UiScale);
  }
#endif
}

void UApplication::UpdateUiScale(int fb_w, int fb_h,
                                 const PlatformUiMetrics &platform)
{
  LastPlatformMetrics = platform;
  LastFramebufferWidth = fb_w;
  LastFramebufferHeight = fb_h;
  PlatformUiMetrics metrics = platform;
  metrics.ScreenWidthPx = fb_w;
  metrics.ScreenHeightPx = fb_h;
  SetUiScale(ResolveEffectiveUiScale(Ui.UiScaleUser, metrics));
}

void UApplication::ApplyLiveUiScale(float user_scale)
{
  Ui.UiScaleUser = std::clamp(user_scale, kGuiMinUserScale, kGuiMaxUserScale);
  PlatformUiMetrics metrics = LastPlatformMetrics;
  metrics.ScreenWidthPx = LastFramebufferWidth;
  metrics.ScreenHeightPx = LastFramebufferHeight;
  SetUiScale(ResolveEffectiveUiScale(Ui.UiScaleUser, metrics));
}

void UApplication::ApplyLiveAudioSettings(const AudioSettings &settings)
{
  if (Core)
  {
    Core->ApplyAudioSettingsLive(settings);
  }
}

void UApplication::DrawPlayerFpViewmodel(int width, int height)
{
  if (World)
  {
    FpViewmodel.DrawPlayerFpViewmodel(*World, Geometry.get(), width, height);
  }
}

void UApplication::RenderFrame(int width, int height, double viewDuration)
{
  const auto renderFrameBegin = std::chrono::high_resolution_clock::now();
  if (World)
  {
    World->SetLastRenderFrameSetupMs(0.0);
    World->SetLastRenderEquipmentSetupMs(0.0);
    World->SetLastGeometryPaintMs(0.0);
    World->SetLastFpViewmodelMs(0.0);
  }
  if (width > 0 && height > 0)
  {
    glViewport(0, 0, width, height);
  }
  else
  {
    CubatariumLogError("App",
                       "RenderFrame skipped viewport: zero framebuffer size");
    return;
  }
  if (State == AppState::Loading && World && Geometry &&
      WarmupCoordinator.TryCompleteFirstPaintBeforeRender(*World, *Geometry))
  {
    EnterGameAfterWorldChange();
  }
  if (State == AppState::MainMenu || State == AppState::Loading)
  {
    glClearColor(0.05f, 0.05f, 0.08f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    GuiContext->Render(width, height, ViewportInsetLeft, ViewportInsetTop,
                       ViewportInsetRight, ViewportInsetBottom);
    return;
  }
  if (Overlays.IsOpen(OverlayId::ItemLab) && Overlays.ItemLab())
  {
    GuiContext->Render(width, height, ViewportInsetLeft, ViewportInsetTop,
                       ViewportInsetRight, ViewportInsetBottom);
    return;
  }
  if (State == AppState::InGame && Geometry && World)
  {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, width, height);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    if (auto camera = World->GetCurrentUserCamera())
    {
      camera->SetViewportSize(width, height);
    }
    World->SetLastRenderFrameSetupMs(
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - renderFrameBegin)
            .count());
    const auto prepareBegin = std::chrono::high_resolution_clock::now();
    Geometry->PrepareFrameRendering();
    const glm::vec4 clearColor = Geometry->GetSkyColor();
    glClearColor(clearColor.r, clearColor.g, clearColor.b, clearColor.a);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    if (Geometry->IsGradientSky())
    {
      Geometry->DrawSkyGradient();
    }
    World->SetLastPrepareFrameMs(
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - prepareBegin)
            .count());

    const auto equipmentSetupBegin = std::chrono::high_resolution_clock::now();
    const WorldViewSettings &view = World->GetViewSettings();
    const auto camera = World->GetCurrentUserCamera();
    Geometry->SetHidePossessedWield(
        ShouldDrawFpViewmodel(view) && camera &&
        camera->GetPerspective() == CameraPerspective::FirstPerson);
    World->SetLastRenderEquipmentSetupMs(
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - equipmentSetupBegin)
            .count());
    const auto geometryPaintBegin = std::chrono::high_resolution_clock::now();
    native_qa::PaintWorldWithAudits(*Geometry, *World, width, height,
                                    viewDuration);
    World->SetLastGeometryPaintMs(
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - geometryPaintBegin)
            .count());
    Geometry->SetHidePossessedWield(false);
  }

  const auto fpViewmodelBegin = std::chrono::high_resolution_clock::now();
  if (State == AppState::InGame && World)
  {
    FpViewmodel.RenderIfEnabled(*World, Geometry.get(), width, height,
                                MinimalOverlayForBench,
                                Overlays.IsOpen(OverlayId::Palette));
  }
  if (World)
  {
    World->SetLastFpViewmodelMs(
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - fpViewmodelBegin)
            .count());
  }

  const auto guiBegin = std::chrono::high_resolution_clock::now();
  const bool hitchGui = World && (World->GetWallFrameDelta() * 1000.0) > 24.0;
  if (State == AppState::InGame && IconSource && !MinimalOverlayForBench &&
      !hitchGui)
  {
    IconSource->WarmupObjectIcons(2);
    IconSource->WarmupCreatureIcons(2);
    IconSource->WarmupItemIcons(2);
  }

  Overlays.RenderAll(*GuiContext, Geometry.get(), width, height,
                     ViewportInsetLeft, ViewportInsetTop, ViewportInsetRight,
                     ViewportInsetBottom, MinimalOverlayForBench,
                     GameSession.get(), World.get(), &Ui);
  if (State == AppState::InGame)
  {
    DragController.DrawDragGhost(GameSession.get(), IconSource.get(),
                                 GuiContext.get(), width, height);
  }
  if (World)
  {
    World->SetLastGuiOverlayMs(
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - guiBegin)
            .count());
  }
  if (World && native_qa::CaptureWorldVisualQa(*World, *this, width, height))
  {
    RequestQuit();
  }
}

bool UApplication::WantsCaptureMouse() const
{
  if (State == AppState::MainMenu || State == AppState::Loading ||
      BlocksGameMouseLook())
  {
    return true;
  }
  return GuiContext->WantsCaptureMouse();
}

bool UApplication::WantsCaptureKeyboard() const
{
  if (State == AppState::MainMenu || State == AppState::Loading)
  {
    return true;
  }
  return Overlays.IsAnyOpen() || GuiContext->WantsCaptureKeyboard();
}

bool UApplication::AllowsWorldMousePlacement() const
{
  return State == AppState::InGame && !Overlays.IsAnyOpen() &&
         !Overlays.IsDeathSpectating() && !(World && World->IsHardcoreDead());
}

bool UApplication::RouteKey(int key, int Action, int Mods)
{
  return InputRouter.RouteKey(*this, key, Action, Mods);
}

bool UApplication::RouteChar(unsigned int Codepoint)
{
  return InputRouter.RouteChar(*this, Codepoint);
}

bool UApplication::RouteMouseButton(int Button, bool Pressed, int x, int y,
                                    int PointerId)
{
  return InputRouter.RouteMouseButton(*this, Button, Pressed, x, y, PointerId);
}

bool UApplication::RouteMouseMove(int x, int y, int PointerId)
{
  return InputRouter.RouteMouseMove(*this, x, y, PointerId);
}

bool UApplication::RouteScroll(double Xoffset, double Yoffset, int mouseX,
                               int mouseY)
{
  return InputRouter.RouteScroll(*this, Xoffset, Yoffset, mouseX, mouseY);
}

#if defined(__ANDROID__)
void UApplication::CancelTouchInput()
{
  if (Overlays.Hud())
  {
    Overlays.Hud()->ReleaseTouchCaptures();
  }
  if (TouchBridge)
  {
    TouchBridge->CancelGestures();
  }
  InputRouter.RouteItemAction(*this, PlayerItemAction::CancelThrow);
  if (GameSession && GameSession->IsDragging())
  {
    GameSession->CancelDrag();
  }
  Overlays.ClearAllCapturesAndPressed();
  if (GuiContext)
  {
    GuiContext->ClearInputState();
  }
}

void UApplication::ReleaseHudJoystickCapture()
{
  if (State == AppState::InGame && Overlays.Hud())
  {
    Overlays.Hud()->ReleaseJoystickCapture();
  }
}

void UApplication::ReleaseHudJoystickCaptureForPointer(int pointerId)
{
  if (State == AppState::InGame && Overlays.Hud())
  {
    Overlays.Hud()->ReleaseJoystickCaptureForPointer(pointerId);
  }
}

void UApplication::TryToggleFlightOnJumpPress()
{
  if (State != AppState::InGame || !World)
  {
    return;
  }
  CreatureHabitat habitat = CreatureHabitat::Terrestrial;
  if (UCreature *controlled = World->GetControlledCreature())
  {
    if (const CreatureDefinition *def =
            World->GetCreatureDefinition(controlled->GetTypeId()))
    {
      habitat = def->habitat;
    }
  }
  if (!ModePolicy::AllowsFlight(World->GetGameMode(), habitat))
  {
    return;
  }
  auto camera = World->GetCurrentUserCamera();
  if (!camera || !camera->TryToggleFlightOnDoubleSpace())
  {
    return;
  }
  if (Geometry)
  {
    const std::string msg =
        camera->GetFreeMove() ? "Flight ON (Space up, Shift down, 2xSpace off)"
                              : "Flight mode OFF";
    Geometry->ShowTransientMessage(msg, 2.5);
  }
}

void UApplication::SubmitConsoleCommand()
{
  if (State == AppState::InGame && Overlays.IsOpen(OverlayId::Console) &&
      Overlays.Console())
  {
    Overlays.Console()->SubmitCommand();
  }
}
#endif

void ApplicationBlockCatalogCallback::operator()() const
{
  owner->RefreshBlockCatalog();
}

void ApplicationCreatureCatalogCallback::operator()() const
{
  owner->RefreshCreatureCatalog();
  if (owner->IconSource)
  {
    owner->IconSource->ClearCreatureIconCache();
  }
  if (owner->CreaturePreviewRenderer)
  {
    owner->CreaturePreviewRenderer->Invalidate();
  }
  if (owner->Overlays.Hud())
  {
    owner->Overlays.Hud()->InvalidateIconCache();
  }
  if (owner->Overlays.Palette())
  {
    owner->Overlays.Palette()->InvalidateGrid();
  }
}

} // namespace cutum
