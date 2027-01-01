#ifndef APPLICATION_H
#define APPLICATION_H

#include "Core/Memory/MemberCallbackStorage.h"

#include "App/ApplicationCursorController.h"
#include "App/ApplicationOperationStorage.h"
#include "App/EnterGameWarmupCoordinator.h"
#include "App/FpViewmodelController.h"
#include "App/IUApplicationState.h"
#include "App/Input/InputRouter.h"
#include "App/InventoryDragController.h"
#include "App/Navigation/ScreenNavigator.h"
#include "App/OverlayManager.h"
#include "App/Platform/CursorCapture.h"
#include "App/Settings/AppSettingsSnapshot.h"
#include "App/Settings/AppState.h"
#include "App/Settings/UiSettings.h"
#include "App/WorldAudioBridge.h"
#include "App/WorldOperationRunner.h"
#include "Core/Progress/IUProgressSink.h"
#include "Game/GameSession.h"
#include "Game/Inventory/SlotInteraction.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiMetrics.h"
#include "Gui/Interfaces/IUGuiClipboard.h"
#include "Gui/Interfaces/IUDeathActions.h"
#include "Gui/Interfaces/IUGuiMenuHost.h"
#include "Gui/Screens/AnvilScreen.h"
#include "Gui/Screens/CharacterSheetScreen.h"
#include "Gui/Screens/ConsoleScreen.h"
#include "Gui/Screens/CraftingScreen.h"
#include "Gui/Screens/CreativePaletteScreen.h"
#include "Gui/Screens/DeathScreen.h"
#include "Gui/Screens/InGameHudScreen.h"
#include "Gui/Screens/PlayerWindowScreen.h"
#include "Gui/Screens/WorldGenPaletteScreen.h"
#include "Gui/Screens/WorldProgressScreen.h"
#include "Gui/Widgets/GuiPopupMenu.h"
#include "ResourcePacks/ResourcePackResolver.h"
#include "WorldGen/Core/ProceduralSettings.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct GLFWwindow;

namespace cutum
{

class UTouchInputBridge;

class UCore;
class UWorld;
class UDesktopPlatformWindow;
class UGeometryEngine;
class UViewEngine;
class UTextRenderer;
class UShaderManager;
class UGuiContext;
class UGuiWidget;
class UGameSession;
class UBlockDefinitionStorage;
class UGuiIconSource;
struct ObjectIconStorage;
struct InventoryIconStorage;
struct CreatureItemIconStorage;
class UContentPreviewRenderer;
class VisualAssetCensus;
struct ContentPreviewRendererStorage;
class UCreaturePreviewRenderer;
class UFpViewmodelRenderer;
enum class FpSwingKind : uint8_t;
class UMainMenuScreen;
struct MainMenuStorage;
class UItemLabScreen;
class UWorldResourcePacksScreen;

class UApplication : public IUGuiMenuHost,
                     public IUApplicationState,
                     public IUDeathActions
{
  friend struct ApplicationBlockCatalogCallback;
  friend struct ApplicationCreatureCatalogCallback;
  friend struct ApplicationShowMenuAction;
  friend struct ApplicationScheduleRetrySaveAction;
  friend struct ApplicationScheduleShowMenuAction;
  friend struct ApplicationChooseSaveFolderAction;
  friend struct ApplicationScheduleChooseSaveFolderAction;
  friend struct ApplicationQuarantineTerrainAction;
  friend struct ApplicationScheduleQuarantineTerrainAction;
  friend struct ApplicationShutdownCompleteAction;
  friend struct ApplicationOperationSourceProbe;
  friend void RunSaveErrorUiProbe(UApplication &application, UCore &core,
                                  UDesktopPlatformWindow &desktop);

public:
  MemberCallbackStorageSnapshot
  InspectStoredActionCallbacks(bool known) const noexcept;
  ApplicationOperationStorage
  InspectOperationStorage(const AllocatorSourcePhase &phase,
                          bool known) const noexcept;
  ApplicationWidgetCallbacks
  InspectWidgetCallbacks(const AllocatorSourcePhase &phase) const noexcept;

  template <class Inspector> void InspectCatalogDomain(Inspector &out) const
  {
    out.BlockStorage(BlockDefinitions, "application");
    out.Core(Core.get());
    out.World(World.get());
    out.Geometry(Geometry.get());
    out.GuiIcon(IconSource.get());
    out.Preview(ContentPreviewRenderer.get());
    out.Viewmodel(FpViewmodel.GetRenderer());
    out.ItemLab(Overlays.ItemLab());
  }

  UApplication(std::shared_ptr<UCore> core, std::shared_ptr<UWorld> world,
               std::shared_ptr<UGeometryEngine> geometry,
               std::shared_ptr<UViewEngine> views,
               std::shared_ptr<UTextRenderer> text_renderer,
               std::shared_ptr<UShaderManager> shader_manager,
               std::shared_ptr<UBlockDefinitionStorage> block_definitions);
  ~UApplication();

  const std::shared_ptr<UWorld> &GetWorldRootForStorage() const noexcept
  {
    return World;
  }
  const std::shared_ptr<UGeometryEngine> &
  GetGeometryRootForStorage() const noexcept
  {
    return Geometry;
  }

  void Startup(const std::string &configPath);
  bool StartupSucceeded() const { return StartupOk; }
  void RequestEnterGame() override;
  /// Вход в игру на следующем кадре (безопасно из onClick кнопки меню).
  void ScheduleEnterGame();
  void ScheduleQuit();
  void RequestQuit();
  /// Window close / quit: cooperative shutdown with progress UI.
  bool TryBeginShutdownFromWindowClose();
  bool DidCompleteWindowClose() const;
  bool IsLoadFailureVisible() const;
  void BeginShutdownOperation(bool saveSession, bool closeAfter);
  void PrepareForShutdown();
  void SetWindow(GLFWwindow *window) { Window = window; }
  /// Flight-sim / benches: skip HUD + icon warmup so wall gates measure
  /// stream/mesh.
  void SetMinimalOverlayForBench(bool enabled)
  {
    MinimalOverlayForBench = enabled;
  }
  void SetTouchInputBridge(UTouchInputBridge *bridge) { TouchBridge = bridge; }
  UTouchInputBridge *GetTouchInputBridge() const { return TouchBridge; }
  bool IsQuitRequested() const { return QuitRequested; }
  void ShowFatalSaveFailure(const std::string &message);
  void HandleWindowFocus(bool focused);

  void Update(double dt);
  void UpdateNativeItemsQa(double dt);
  void RecordItemPerformanceFrame(double wallMs, double swapMs);
  void UpdateItemLab(double dt);
  void OpenPlayerWindow(int section);
  UGuiWidget *GetPlayerWindowRoot();
  void RunPlayerWindowQa(const std::string &path);
  void RunInventoryIconsQa(const std::string &path);
  void ToggleItemLab() override;
  void RunItemLabQa(const std::string &path);
  void ShowInteractionMessage(const std::string &message, float seconds = 2.f);

  void DrawPlayerFpViewmodel(int width, int height);
  void RenderFrame(int width, int height, double viewDuration);
  void NotifyFpSwing(FpSwingKind kind);
  void NotifyFpUseVisual(const std::string &presetId, bool hold);
  void ClearFpHeldVisual();
  void EndFpUseVisual();
  void OpenCraftingScreen() override;
  void OpenAnvilScreen();
  bool OpenChestScreen(const glm::ivec3 &chestPos);
  void CloseChestScreen();
  void OpenNpcInteractionScreen(uint64_t npcId);
  void CloseNpcInteractionScreen();
  void SetViewportInsets(int left, int top, int right, int bottom);
  void SetKeyboardInsetBottom(int bottom);
  void SetUiScale(float scale);
  float GetUiScale() const { return UiScale; }
  void UpdateUiScale(int fb_w, int fb_h, const PlatformUiMetrics &platform);
  void ApplyLiveUiScale(float user_scale) override;
  void ApplyLiveAudioSettings(const AudioSettings &settings) override;

  bool RouteKey(int key, int Action, int Mods);
  bool RouteChar(unsigned int Codepoint);
  bool RouteMouseButton(int Button, bool Pressed, int x, int y,
                        int PointerId = -1);
  bool RouteMouseMove(int x, int y, int PointerId = -1);
  bool RouteScroll(double Xoffset, double Yoffset, int mouseX, int mouseY);
#if defined(__ANDROID__)
  void CancelTouchInput();
  void ReleaseHudJoystickCapture();
  void ReleaseHudJoystickCaptureForPointer(int pointerId);
  void TryToggleFlightOnJumpPress();
  void SubmitConsoleCommand();
#endif

  // IUApplicationState
  AppState GetState() const override { return State; }
  void SetState(AppState state) override { State = state; }
  bool HasWorldSession() const override { return WorldSessionActive; }
  MenuSubview GetMenuSubview() const override { return ActiveMenuSubview; }
  void SetMenuSubview(MenuSubview subview) override
  {
    ActiveMenuSubview = subview;
  }
  bool IsFreeCursor() const override { return FreeCursor; }
  void SetFreeCursor(bool freeCursor) override { FreeCursor = freeCursor; }
  UWorld *GetWorldPtr() const override { return World.get(); }
  UGeometryEngine *GetGeometryPtr() const override { return Geometry.get(); }
  UGuiContext *GetGuiPtr() const override { return GuiContext.get(); }
  UGameSession *GetGameSessionPtr() const override { return GameSession.get(); }
  GLFWwindow *GetWindowPtr() const override { return Window; }
  IUGuiMenuHost *GetMenuHost() override { return this; }
  UOverlayManager &GetOverlays() override { return Overlays; }
  const UOverlayManager &GetOverlays() const override { return Overlays; }
  UInventoryDragController &GetDragController() override
  {
    return DragController;
  }
  UScreenNavigator &GetScreenNavigator() override { return ScreenNav; }
  const UiSettings &GetUiSettings() const override { return Ui; }
  UWorldProgressScreen *GetProgressScreen() const override
  {
    return ProgressScreen;
  }
  void SetProgressScreen(UWorldProgressScreen *screen) override
  {
    ProgressScreen = screen;
  }
  UMainMenuScreen *GetMainMenuScreen() const override { return MainMenuScreen; }
  void SetMainMenuScreen(UMainMenuScreen *screen) override
  {
    MainMenuScreen = screen;
  }
  void SyncCursorVisibility() override;
  void ClearGameplayKeyboard() override;
  void RecaptureMouseForLook() override;
  void OpenMenuFromGame() override;
  void ScheduleReturnToMainMenu() override;
  void ScheduleShowMainMenu() override;
  bool TryRouteInGameOverlay(const GuiMouseEvent &event,
                             bool Pressed) override;
  void FinishInventoryPointerGesture(const GuiMouseEvent &event) override;

  UGuiContext &GetGui() { return *GuiContext; }
  const UGuiContext &GetGui() const { return *GuiContext; }
  MainMenuStorage InspectMainMenuStorage() const noexcept;
  InGameHudStorage InspectHudStorage() const noexcept;
  ConsoleStorage InspectConsoleStorage() const noexcept;
  DeathScreenStorage InspectDeathScreenStorage() const noexcept;
  PlayerWindowStorage InspectPlayerWindowStorage() const noexcept;
  PaletteGridStorage InspectPaletteGridStorage() const noexcept;
  WorldGenPaletteStorage InspectWorldGenPaletteStorage() const noexcept;
  ContentPreviewRendererStorage InspectContentPreviewStorage() const noexcept;
  ObjectIconStorage InspectObjectIconStorage() const noexcept;
  InventoryIconStorage InspectInventoryIconStorage() const noexcept;
  CreatureItemIconStorage InspectCreatureItemIconStorage() const noexcept;
  void InspectVisualAssets(VisualAssetCensus &census) const;
  void InspectRenderImages(class RenderImageCensus &out) const;
  void InspectGuiGpuBuffers(class TerrainGpuBufferCensus &out) const;
  void InspectPreviewGpuBuffers(class TerrainGpuBufferCensus &out) const;
  void InspectIconReadbackGpuBuffers(class TerrainGpuBufferCensus &out) const;
  void InspectActorGpuBuffers(class TerrainGpuBufferCensus &out) const;
  UGameSession &GetGameSession() { return *GameSession; }
  bool WantsCaptureMouse() const;
  bool WantsCaptureKeyboard() const;
  bool AllowsWorldMousePlacement() const;
  int GetHotbarCountSetting() const { return Ui.HotbarCount; }
  void SetHotbarCountSetting(int count);

  // IUGuiMenuHost
  void ReturnToMainMenu() override;
  void SaveWorldSessionIfNeeded();
  void SaveIfNeededAndProceed(std::function<void()> proceed) override;
  AppSettingsSnapshot LoadAppSettingsSnapshot() const override;
  ProceduralSettings LoadProceduralTemplate() const override;
  void
  SaveAppAndTemplateSettings(const AppSettingsSnapshot &app,
                             const ProceduralSettings &procedural) override;
  void CreateNewWorld(const NewWorldRequest &request) override;
  void LoadSelectedWorld(const std::string &worldName) override;
  void RefreshWorldList() override;
  const std::vector<std::string> &GetWorldNames() const override;
  std::vector<InstalledPackInfo> ListInstalledResourcePacks() const override;
  std::vector<std::string> GetDefaultEnabledResourcePacks() const override;
  ResourcePackSelection GetDefaultResourcePackSelection() const override;
  std::vector<std::string>
  PeekWorldResourcePacks(const std::string &worldName) const override;
  ResourcePackSelection GetCurrentWorldResourcePackSelection() const override;
  bool ApplyResourcePacksToCurrentWorld(
      const ResourcePackSelection &selection) override;
  ThrowSettings GetCurrentThrowSettings() const override;
  bool ApplyThrowSettings(const ThrowSettings &) override;
  WorldViewSettings GetCurrentWorldViewSettings() const override;
  bool ApplyViewSettingsToCurrentWorld(const WorldViewSettings &view) override;
  bool ApplyWorldSettings(const ResourcePackSelection &selection,
                          const WorldViewSettings &view) override;

  void ShowSettings();
  void ShowWorldSettings();
  void ShowNewWorld();
  void ShowLoadWorld();
  void CloseCreativePalette();
  void BeginWorldOperation(WorldRunnerRequest request,
                           std::function<void()> onComplete = nullptr);
  void OnWorldOperationFinished();
  void RespawnPlayerFromDeathScreen() override;
  void SpectateFromDeathScreen() override;
  void ScheduleReturnFromDeathScreen() override;

private:
  void InitializePreviewAndIconRenderers();
  void ShowWorldProgressScreen();
  void InstallSaveRecoveryActions();
  void ChooseSaveFolder();
  void QuarantineUnreadableTerrainAndSave();
  void TickWorldMetadataSave(std::chrono::steady_clock::time_point now);
  void ShowMainMenu();
  void SaveActiveWorldIfNeeded();
  void ScheduleDeferredMenuAction(std::function<void()> Action);
  void RunPendingMenuAction();
  void EnterGameAfterWorldChange();
  void RefreshBlockCatalog();
  void RefreshCreatureCatalog();
  void ShowInGameHud();
  void BuildDeathOverlay();
  void BuildWorldGenOverlay();
  void CloseCraftingScreen();
  void CloseAnvilScreen();
  void CloseWorldGenScreen();
  void UpdateDeathOverlay();
  void OnGameplayViewProjectionChanged();
  void EnterInGameInputState();
  bool UsesUiPointer() const;
  bool BlocksGameMouseLook() const;
  void RunOwnershipUiQa(const std::string &path);
  void TickLoadingState(double dt);

  UScreenNavigator ScreenNav;
  const std::optional<std::filesystem::path> *SaveFolderProbeChoice{nullptr};
  UInputRouter InputRouter;
  UWorldAudioBridge AudioBridge;
  UFpViewmodelController FpViewmodel;
  UApplicationCursorController CursorController;
  UEnterGameWarmupCoordinator WarmupCoordinator;
  UOverlayManager Overlays;
  UInventoryDragController DragController;

  std::shared_ptr<UCore> Core;
  std::shared_ptr<UWorld> World;
  std::shared_ptr<UGeometryEngine> Geometry;
  std::shared_ptr<UViewEngine> Views;
  std::shared_ptr<UTextRenderer> TextRenderer;
  std::shared_ptr<UShaderManager> ShaderManager;
  std::shared_ptr<UBlockDefinitionStorage> BlockDefinitions;

  std::unique_ptr<UGuiContext> GuiContext;
  std::unique_ptr<UGameSession> GameSession;

  AppState State{AppState::MainMenu};
  UiSettings Ui;
  GLFWwindow *Window{nullptr};
  bool FreeCursor{false};
  bool WorldSessionActive{false};
  bool PendingEnterGame{false};
  bool PendingQuit{false};
  bool PendingShutdownSave{false};
  bool ShutdownCloseAfter{false};
  bool ShutdownFromWindowClose{false};
  bool StartupOk{false};
  bool MinimalOverlayForBench{false};
  std::function<void()> PendingMenuAction;
  std::function<void()> WorldOpOnComplete;
  bool QuitRequested{false};

  UWorldProgressScreen *ProgressScreen{nullptr};
  std::unique_ptr<UWorldOperationRunner> WorldOpRunner;
  ULatestProgressSink ProgressSink;

  std::unique_ptr<UGuiIconSource> IconSource;
  std::shared_ptr<UCreaturePreviewRenderer> CreaturePreviewRenderer;
  std::unique_ptr<UContentPreviewRenderer> ContentPreviewRenderer;
  std::unique_ptr<IUGuiClipboard> Clipboard;

  MenuSubview ActiveMenuSubview{MenuSubview::Main};
  UMainMenuScreen *MainMenuScreen{nullptr};
  UTouchInputBridge *TouchBridge{nullptr};
  float UiScale{1.f};
  PlatformUiMetrics LastPlatformMetrics{};
  int LastFramebufferWidth{0};
  int LastFramebufferHeight{0};
  int ViewportInsetLeft{0};
  int ViewportInsetTop{0};
  int ViewportInsetRight{0};
  int ViewportInsetBottom{0};
  int KeyboardInsetBottom{0};
};

} // namespace cutum
#endif
