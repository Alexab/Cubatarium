#ifndef IN_GAME_HUD_SCREEN_H
#define IN_GAME_HUD_SCREEN_H

#include "App/Settings/UiSettings.h"
#include "Game/Inventory/SlotInteraction.h"
#include "Gui/Core/GuiScreenBase.h"
#include "Gui/Core/GuiTypes.h"
#include "Gui/Interfaces/IUHotbarViewModel.h"
#include <array>
#include <memory>
#include <string>
#include <vector>
#if defined(__ANDROID__)
#include "Gui/Widgets/GuiTouchControls.h"
#include <functional>
#endif

namespace cutum
{

class IUHudViewModel;
class IUGuiIconSource;
class UGuiSlot;
class UGuiPanel;
class UGuiLabel;
class UHudVitalsWidget;
class IUGuiRenderer;
struct GuiTheme;
class UGuiContext;

struct InGameHudStorage
{
  size_t screen_bytes{}, widgets{}, widget_bytes{}, children_bytes{}, slot_index_bytes{}, text_bytes{};
  size_t slots{}, visible_slots{}, callbacks{}, callback_bytes{}, requested{};
  std::array<bool, 4> groups{};
  bool present{}, bindings_match{}, supported{};
};

class UInGameHudScreen : public UGuiScreenBase
{
public:
  UInGameHudScreen(IUHudViewModel *session, const GuiTheme *theme,
                   IUGuiIconSource *icons);
  ~UInGameHudScreen();

  bool PickSlot(int x, int y, SlotAddress &out);

  void Update(double dt) override;
  void Build(UGuiContext &ctx) override;
  void OnViewportChanged(int width, int height) override;
  void OnMetricsChanged(const GuiMetrics &metrics) override;
  void SetPointerPosition(int x, int y);
  void SetInteractivePointer(bool interactive) noexcept
  {
    InteractivePointer = interactive;
  }
  void SetHudSettings(HudVitalsLayout layout, HudVitalsStyle style,
                      bool showWorldMeta) noexcept;
  int GetChatAnchorY() const noexcept;
  const UHudVitalsWidget *GetVitalsWidgetForTest() const noexcept
  {
    return VitalsWidget;
  }
  GuiRect GetHotbarRectForTest() const noexcept { return HotbarRect; }
  GuiRect GetCarryHintBoundsForTest() const noexcept;
  GuiRect GetCoordsBoundsForTest() const noexcept;
  void InvalidateIconCache() noexcept { IconsSyncedOnce = false; }
  size_t GetLayoutPassCountForTest() const noexcept { return LayoutPassCount; }
  size_t GetSlotSyncPassCountForTest() const noexcept
  {
    return SlotSyncPassCount;
  }
  size_t GetIconSyncPassCountForTest() const noexcept
  {
    return IconSyncPassCount;
  }
  void SetInteractionKeys(std::string grab, std::string windup)
  {
    GrabHintKey = std::move(grab);
    ThrowHintKey = std::move(windup);
  }
#if defined(__ANDROID__)
  void ConfigureTouchControls(class UTouchInputBridge *bridge,
                              std::function<void()> onMenu,
                              std::function<void()> onInventory,
                              std::function<void()> onConsole,
                              std::function<void()> onJumpPress,
                              TouchIsoControlCallbacks isoCallbacks = {});
  void InvalidateTouchControlsLayout();
  bool RouteTouchMove(int PointerId, int x, int y);
  void ReleaseJoystickCapture();
  void ReleaseJoystickCaptureForPointer(int pointer_id);
  void ReleaseTouchCaptures();
  bool HitTestTouchControls(int x, int y) const;
  void RenderTouchControlsOverlay(class UGuiContext &ctx, int width,
                                  int height);
#endif
  /// Обновить текстуры слотов; вызывать после отрисовки мира (FBO-иконки
  /// prefab).
  void SyncSlotIcons();
  InGameHudStorage InspectOwnedStorage(const UGuiContext &context,
                                        const IUHudViewModel *session,
                                        const IUGuiIconSource *icons) const noexcept;

private:
  struct SelectSlotAction;
  struct DragSlotAction;
  std::string GrabHintKey{"v"}, ThrowHintKey{"r"};
  void EnsureHotbarWidgets();
  void EnsureVitalWidgets();
  void EnsureModeBadge();
  bool NeedsLayoutRefresh() const;
  void LayoutIfDirty();
  void LayoutHotbar();
  void LayoutVitals();
  void LayoutModeBadge();
  void EnsureDebugInfoWidgets();
  void LayoutDebugInfo();
  void UpdateDebugInfo();
  size_t ComputeHudSlotsSignature() const;
  void UpdateSlotData(size_t slotsSignature);
  void UpdateVitalBars(double dt);
  void UpdateModeBadge();
  void UpdateTooltips(size_t slotsSignature, double dt);
  UGuiSlot &HotbarSlot(size_t bar, size_t index) const;
  std::string FormatHotbarTooltip(const HotbarSlotView &slot) const;

  IUHudViewModel *Session{nullptr};
  IUGuiIconSource *Icons{nullptr};
  const GuiTheme *Theme;
  UGuiPanel *RootPanel{nullptr};
  std::vector<UGuiSlot *> PrimarySlots;
  std::vector<UGuiSlot *> SecondarySlots;
  UGuiPanel *HotbarDivider{nullptr};
  UGuiLabel *Tooltip{nullptr};
  UGuiLabel *ModeBadge{nullptr};
  UGuiLabel *CarryHint{nullptr};
  float CarryHintDebt{0};
  UHudVitalsWidget *VitalsWidget{nullptr};
  HudVitalsLayout VitalsLayout{HudVitalsLayout::BottomCenter};
  HudVitalsStyle VitalsStyle{HudVitalsStyle::Segments};
  bool ShowWorldMeta{true};
  bool InteractivePointer{true};
  bool LastVitalsVisible{false};
  bool LastVitalsSubmerged{false};
  bool LastVitalsHasArmor{false};
  size_t LastVitalsEffectCount{0};
  GuiRect HotbarRect{};
  int SecondaryLeftEdge{0};
  UGuiLabel *WorldNameInfo{nullptr};
  UGuiLabel *VersionInfo{nullptr};
  UGuiLabel *CoordsInfo{nullptr};
  IUGuiRenderer *Renderer{nullptr};
  int PointerX{-1};
  int PointerY{-1};
  bool HotbarBuilt{false};
  bool VitalsBuilt{false};
  bool ModeBadgeBuilt{false};
  bool DebugInfoBuilt{false};
  int LastLayoutW{0};
  int LastLayoutH{0};
  int LastLayoutOffsetX{0};
  int LastLayoutOffsetY{0};
  int LastThemeSlotSize{0};
  int LastThemeFontSize{0};
  int LastThemePadding{0};
  size_t LastLayoutBarCount{0};
  bool LayoutDirty{true};
  size_t LastSlotSignature{0};
  size_t LastIconSignature{0};
  bool SlotsSyncedOnce{false};
  bool IconsSyncedOnce{false};
  bool AnySlotMissingIcon{false};
  size_t LastTooltipSignature{0};
  int LastTooltipPointerX{-2};
  int LastTooltipPointerY{-2};
  int LastTooltipGameMode{-1};
  bool LastTooltipInteractive{true};
  bool TooltipSyncedOnce{false};
  bool TooltipShowingBanner{false};
  float ActiveBannerSeconds{0.f};
  size_t LastBannerKeyHash{0};
  bool BannerInitialized{false};
  size_t LastWorldNameHash{0};
  bool WorldNameCached{false};
  int LastCoordX{0};
  int LastCoordY{0};
  int LastCoordZ{0};
  bool CoordsCached{false};
  size_t LayoutPassCount{0};
  size_t SlotSyncPassCount{0};
  size_t IconSyncPassCount{0};
#if defined(__ANDROID__)
  std::unique_ptr<class UGuiTouchControls> TouchControls;
#endif
};

} // namespace cutum

#endif
