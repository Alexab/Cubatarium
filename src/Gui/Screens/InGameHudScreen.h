#ifndef IN_GAME_HUD_SCREEN_H
#define IN_GAME_HUD_SCREEN_H

#include "Game/Inventory/SlotInteraction.h"
#include "Gui/Core/GuiScreenBase.h"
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

class UGameSession;
class IUGuiIconSource;
class UGuiSlot;
class UGuiPanel;
class UGuiLabel;
class UGuiRenderer;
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
  UInGameHudScreen(UGameSession *session, const GuiTheme *theme,
                   IUGuiIconSource *icons);
  ~UInGameHudScreen();

  bool PickSlot(int x, int y, SlotAddress &out);

  void Update(double dt) override;
  void Build(UGuiContext &ctx) override;
  void OnViewportChanged(int width, int height) override;
  void SetPointerPosition(int x, int y);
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
  InGameHudStorage InspectOwnedStorage(const UGuiContext &context, const UGameSession *session,
                                        const IUGuiIconSource *icons) const noexcept;

private:
  struct SelectSlotAction;
  struct DragSlotAction;
  std::string GrabHintKey{"v"}, ThrowHintKey{"r"};
  void EnsureHotbarWidgets();
  void EnsureVitalWidgets();
  void EnsureModeBadge();
  void LayoutHotbar();
  void LayoutVitals();
  void LayoutModeBadge();
  void EnsureDebugInfoWidgets();
  void LayoutDebugInfo();
  void UpdateDebugInfo();
  void UpdateSlotData();
  void UpdateVitalBars();
  void UpdateModeBadge();
  void UpdateTooltips();
  UGuiSlot &HotbarSlot(size_t bar, size_t index) const;
  std::string FormatHotbarTooltip(const HotbarSlotView &slot) const;

  UGameSession *Session{nullptr};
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
  class VitalBar;
  VitalBar *HealthLabel{nullptr};
  VitalBar *SatietyLabel{nullptr};
  VitalBar *ThirstLabel{nullptr};
  VitalBar *FatigueLabel{nullptr};
  VitalBar *BreathLabel{nullptr};
  float LastHealth{-1.f};
  float DamageFlashSeconds{0.f};
  UGuiLabel *WorldNameInfo{nullptr};
  UGuiLabel *VersionInfo{nullptr};
  UGuiLabel *CoordsInfo{nullptr};
  UGuiRenderer *Renderer{nullptr};
  int PointerX{-1};
  int PointerY{-1};
  bool HotbarBuilt{false};
  bool VitalsBuilt{false};
  bool ModeBadgeBuilt{false};
  bool DebugInfoBuilt{false};
#if defined(__ANDROID__)
  std::unique_ptr<class UGuiTouchControls> TouchControls;
#endif
};

} // namespace cutum

#endif
