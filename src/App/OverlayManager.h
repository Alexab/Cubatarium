#ifndef OVERLAY_MANAGER_H
#define OVERLAY_MANAGER_H

#include "Game/GuiViewModels.h"
#include "Gui/Core/GuiMetrics.h"
#include "Gui/Core/GuiTypes.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace cutum
{

class UApplication;
class UGameSession;
class UWorld;
class UGeometryEngine;
class UGuiContext;
class IUGuiRenderer;
class UGuiWidget;
class IUGuiIconSource;
class UContentPreviewRenderer;
class UCreaturePreviewRenderer;
class UTouchInputBridge;
class UInGameHudScreen;
class UConsoleScreen;
class UCreativePaletteScreen;
class UCraftingScreen;
class UAnvilScreen;
class UChestScreen;
class UNpcInteractionScreen;
class UDeathScreen;
class UCharacterSheetScreen;
class UPlayerWindowScreen;
class UWorldGenPaletteScreen;
class UItemLabScreen;
class UGuiPopupMenu;
struct UiSettings;

enum class OverlayId : uint8_t
{
  Console = 0,
  Palette,
  WorldGen,
  CharacterSheet,
  Crafting,
  Anvil,
  Chest,
  NpcInteraction,
  Death,
  ItemLab,
  Count
};

enum class OverlayPointerCapture : uint8_t
{
  None = 0,
  Palette,
  Console,
  Hud,
  WorldGen,
  CharacterSheet,
  Crafting,
  Anvil,
  Chest,
  NpcInteraction,
  Death
};

struct OverlayEscapeResult
{
  bool Handled{false};
  bool ClearGuiInput{false};
  bool ClearGameplayKeys{false};
  bool SyncCursor{false};
  bool OpenMainMenu{false};
};

struct OverlayProbeSnapshot
{
  bool ConsoleOpen{false};
  bool PaletteOpen{false};
  bool SuppressConsoleToggleChar{false};
};

/// Unified registry and pointer-capture manager for all in-game overlays
/// (replaces 9 scattered boolean flags and duplicated routing in UApplication).
class UOverlayManager
{
public:
#if defined(__ANDROID__)
  static constexpr int kMaxOverlayPointers = 32;
#else
  static constexpr int kMaxOverlayPointers = 10;
#endif
  static constexpr size_t kOverlayCount = static_cast<size_t>(OverlayId::Count);

  UOverlayManager();
  ~UOverlayManager();

  bool IsOpen(OverlayId id) const noexcept;
  void SetOpen(OverlayId id, bool open) noexcept;
  bool IsAnyOpen() const noexcept;

  bool IsDeathSpectating() const noexcept { return DeathSpectating; }
  void SetDeathSpectating(bool spectating) noexcept
  {
    DeathSpectating = spectating;
  }
  bool IsControlsHelpVisible() const noexcept { return ControlsHelpVisible; }
  void SetControlsHelpVisible(bool visible) noexcept
  {
    ControlsHelpVisible = visible;
  }
  void ToggleControlsHelp() noexcept
  {
    ControlsHelpVisible = !ControlsHelpVisible;
  }
  bool IsSuppressConsoleToggleChar() const noexcept
  {
    return SuppressConsoleToggleChar;
  }
  void SetSuppressConsoleToggleChar(bool suppress) noexcept
  {
    SuppressConsoleToggleChar = suppress;
  }

  OverlayProbeSnapshot CaptureProbeSnapshot() const noexcept;
  void RestoreProbeSnapshot(const OverlayProbeSnapshot &snapshot) noexcept;

  void CloseOverlay(OverlayId id, bool postCloseAudio = false);
  void CloseWorldMenuOverlays() noexcept;
  void CloseAllInGameOverlays(UGameSession *session);
  OverlayEscapeResult HandleEscapeKey();

  void OpenPlayerWindow(UWorld *world, UGameSession *session, int section);
  void OpenCrafting(UWorld *world);
  void OpenAnvil(UWorld *world);
  bool OpenChest(UWorld *world, uint64_t playerId, const glm::ivec3 &chestPos);
  void OpenNpcInteraction(UWorld *world, uint64_t playerId, uint64_t npcId);
  void OpenWorldGen();
  void ToggleCharacterSheet(UGuiContext *gui);
  void ToggleConsole(UGuiContext *gui, bool &needsClearGameplayKeys);
  void OpenConsoleWithPrefix(UGuiContext *gui, const std::string &prefix,
                             bool closeOnSubmit, bool &needsClearGameplayKeys);

  void SetDeathOverlayVisible(bool visible);
  void UpdateDeathOverlay(UWorld *world, bool &needsSyncCursor);
  void BuildDeathOverlay(UApplication &app, UGuiContext &gui);
  void BuildWorldGenOverlay(UWorld *world, UGameSession *session,
                            UGuiContext &gui, IUGuiIconSource *icons,
                            UContentPreviewRenderer *preview);
  void BuildAllInGameOverlays(
      UApplication &app, UGuiContext &gui, UGameSession *session,
      UWorld *world, IUGuiIconSource *icons, UContentPreviewRenderer *preview,
      UCreaturePreviewRenderer *creaturePreview, UTouchInputBridge *touchBridge);

  void NotifyAllMetricsChanged(const GuiMetrics &metrics);
  void UpdateAll(double dt, UWorld *world, const UiSettings &ui,
                 bool &needsSyncCursor);
  void RenderAll(UGuiContext &gui, UGeometryEngine *geometry, int width,
                 int height, int insetL, int insetT, int insetR, int insetB,
                 bool minimalOverlayForBench,
                 const UGameSession *session = nullptr,
                 const UWorld *world = nullptr,
                 const UiSettings *ui = nullptr);

  int NormalizePointer(int pointerId) const noexcept;
  bool HasAnyCapture() const noexcept;
  OverlayPointerCapture GetCapture(int pointerIndex) const noexcept
  {
    return PointerCaptures[pointerIndex];
  }
  void SetCapture(int pointerIndex, OverlayPointerCapture capture) noexcept
  {
    PointerCaptures[pointerIndex] = capture;
  }
  void CancelCapture(OverlayPointerCapture capture);
  void ClearAllCapturesAndPressed();

  UGuiWidget *GetPressedWidget() const noexcept { return PressedWidget; }
  void SetPressedWidget(UGuiWidget *widget) noexcept { PressedWidget = widget; }
#if defined(__ANDROID__)
  UGuiWidget *GetHudTouch(int pointerIndex) const noexcept
  {
    return HudTouches[pointerIndex];
  }
  void SetHudTouch(int pointerIndex, UGuiWidget *widget) noexcept
  {
    HudTouches[pointerIndex] = widget;
  }
#endif

  UGuiWidget *GetPlayerWindowRoot() const;
  bool RoutePointerDown(const GuiMouseEvent &event, IUGuiRenderer &renderer);
  bool RouteCapturedMove(const GuiMouseEvent &event, int pointerId);
  bool RouteHoverMove(const GuiMouseEvent &event);
  void RouteCapturedUpFallback(const GuiMouseEvent &event, int pointerIndex);
  bool RouteScroll(const GuiScrollEvent &event, int mouseX, int mouseY);
  void SyncPointerPressedAfterRelease(bool wasCrafting, bool wasWorldGen);

  UInGameHudScreen *Hud() const noexcept { return HudScreen.get(); }
  UConsoleScreen *Console() const noexcept { return ConsoleScreen.get(); }
  UCreativePaletteScreen *Palette() const noexcept
  {
    return PaletteScreen.get();
  }
  UCraftingScreen *Crafting() const noexcept { return CraftingScreen.get(); }
  UAnvilScreen *Anvil() const noexcept { return AnvilScreen.get(); }
  UChestScreen *Chest() const noexcept { return ChestScreen.get(); }
  UNpcInteractionScreen *NpcInteraction() const noexcept
  {
    return NpcInteractionScreen.get();
  }
  UDeathScreen *Death() const noexcept { return DeathScreen.get(); }
  UCharacterSheetScreen *CharacterSheet() const noexcept
  {
    return CharacterSheetScreen.get();
  }
  UPlayerWindowScreen *PlayerWindow() const noexcept
  {
    return PlayerWindowScreen.get();
  }
  UWorldGenPaletteScreen *WorldGen() const noexcept
  {
    return WorldGenScreen.get();
  }
  const UWorldGenPaletteViewModel *WorldGenVm() const noexcept
  {
    return &WorldGenViewModel;
  }
  UWorldAnvilViewModel &MutableAnvilVm() noexcept { return AnvilViewModel; }
  UWorldCraftingViewModel &MutableCraftingVm() noexcept
  {
    return CraftingViewModel;
  }
  UWorldGenPaletteViewModel &MutableWorldGenVm() noexcept
  {
    return WorldGenViewModel;
  }
  UItemLabScreen *ItemLab() const noexcept { return ItemLabScreen; }
  UGuiPopupMenu *Popup() const noexcept { return OverlayPopup.get(); }

  void SetItemLabScreen(UItemLabScreen *screen) noexcept
  {
    ItemLabScreen = screen;
  }
  void SetCraftingScreen(std::unique_ptr<UCraftingScreen> screen);
  void SetAnvilScreen(std::unique_ptr<UAnvilScreen> screen);
  void SetWorldGenScreen(std::unique_ptr<UWorldGenPaletteScreen> screen);
  void ResetDeathScreen();
  void ResetWorldGenScreen();

private:
  static size_t Index(OverlayId id) noexcept { return static_cast<size_t>(id); }
  UGuiWidget *RouteRootDown(UGuiWidget *root, const GuiMouseEvent &event,
                            IUGuiRenderer &renderer);

  std::array<bool, kOverlayCount> OpenFlags{};
  bool DeathSpectating{false};
  bool ControlsHelpVisible{false};
  bool SuppressConsoleToggleChar{false};

#if defined(__ANDROID__)
  std::array<UGuiWidget *, kMaxOverlayPointers> HudTouches{};
#endif
  std::array<OverlayPointerCapture, kMaxOverlayPointers> PointerCaptures{};
  UGuiWidget *PressedWidget{nullptr};

  std::unique_ptr<UInGameHudScreen> HudScreen;
  std::unique_ptr<UConsoleScreen> ConsoleScreen;
  std::unique_ptr<UCreativePaletteScreen> PaletteScreen;
  std::unique_ptr<UCraftingScreen> CraftingScreen;
  std::unique_ptr<UAnvilScreen> AnvilScreen;
  std::unique_ptr<UChestScreen> ChestScreen;
  std::unique_ptr<UNpcInteractionScreen> NpcInteractionScreen;
  std::unique_ptr<UDeathScreen> DeathScreen;
  std::unique_ptr<UCharacterSheetScreen> CharacterSheetScreen;
  std::unique_ptr<UPlayerWindowScreen> PlayerWindowScreen;
  std::unique_ptr<UWorldGenPaletteScreen> WorldGenScreen;
  UWorldAnvilViewModel AnvilViewModel;
  UWorldChestViewModel ChestViewModel;
  UWorldNpcInteractionViewModel NpcInteractionViewModel;
  UWorldCraftingViewModel CraftingViewModel;
  UWorldGenPaletteViewModel WorldGenViewModel;
  UItemLabScreen *ItemLabScreen{nullptr};
  std::unique_ptr<UGuiPopupMenu> OverlayPopup;
};

} // namespace cutum

#endif // OVERLAY_MANAGER_H
