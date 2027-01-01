#ifndef HUD_VITALS_WIDGET_H
#define HUD_VITALS_WIDGET_H

#include "App/Settings/UiSettings.h"
#include "Creatures/Stats/CreatureVitals.h"
#include "Gui/Interfaces/IUHudViewModel.h"
#include "Gui/Widgets/GuiWidget.h"
#include <glm/glm.hpp>

namespace cutum
{

struct GuiTheme;

/// Minimalist, zero-allocation survival vitals HUD cluster supporting
/// configurable placement (BottomCenter / TopLeft / BottomDock) and
/// visual style (Bars / Segments / UnitFrame / Numeric).
class UHudVitalsWidget final : public UGuiWidget
{
public:
  explicit UHudVitalsWidget(const GuiTheme *theme);

  const GuiTheme *GetTheme() const noexcept { return Theme; }

  void SetLanguage(UiLanguage language) noexcept { Language = language; }
  void SetConfiguration(HudVitalsLayout layout, HudVitalsStyle style) noexcept;
  HudVitalsLayout GetLayoutMode() const noexcept { return LayoutMode; }
  HudVitalsStyle GetStyleMode() const noexcept { return StyleMode; }

  void SetVitalsData(bool survivalVisible, const CreatureVitals *vitals,
                     bool headSubmerged,
                     const HudVitalsStatusSnapshot &status,
                     double dt) noexcept;

  /// Compute outer bounds and internal anchors from the viewport & hotbar rect.
  void ComputeLayout(int offsetX, int offsetY, int viewportW, int viewportH,
                     const GuiRect &hotbarRect, int rightReservedEdge,
                     int topLeftStartY) noexcept;

  /// Top Y of bottom-anchored vitals (so CarryHint / item banner stack cleanly
  /// above). Returns hotbarRect.Y when vitals are not anchored at bottom-center
  /// or are hidden.
  int GetBottomCenterTopY() const noexcept { return BottomCenterTopY; }

  /// Top Y of left-wing bottom dock (so bottom-left chat feed never overlaps).
  int GetBottomLeftTopY() const noexcept { return BottomLeftTopY; }

  /// Effective layout actually active after narrow-viewport fallback.
  HudVitalsLayout GetEffectiveLayout() const noexcept
  {
    return EffectiveLayout;
  }

  /// Primary bounding rectangle of the vitals cluster (for layout/overlap tests).
  GuiRect GetClusterRect() const noexcept { return ClusterRect; }
  /// Right wing rectangle when EffectiveLayout == BottomDock, else empty.
  GuiRect GetRightWingRect() const noexcept { return RightWingRect; }

  void Draw(IUGuiRenderer &renderer) override;

private:
  const char *Tr(const char *key) const noexcept;
  bool ShowBreath() const noexcept;
  bool ShowArmor() const noexcept;
  float WarningPulseAlpha() const noexcept;

  void DrawBarsBottomCenter(IUGuiRenderer &renderer) const;
  void DrawBarsTopLeft(IUGuiRenderer &renderer) const;
  void DrawBarsDock(IUGuiRenderer &renderer) const;

  void DrawSegmentsBottomCenter(IUGuiRenderer &renderer) const;
  void DrawSegmentsTopLeft(IUGuiRenderer &renderer) const;
  void DrawSegmentsDock(IUGuiRenderer &renderer) const;

  void DrawUnitFrameCard(IUGuiRenderer &renderer, const GuiRect &card,
                         bool effectsBelow) const;
  void DrawNumericStrip(IUGuiRenderer &renderer, const GuiRect &strip,
                        bool twoColumnGrid) const;
  void DrawNumericDock(IUGuiRenderer &renderer) const;

  void DrawSingleBar(IUGuiRenderer &renderer, const GuiRect &box,
                     const char *label, float current, float maximum,
                     const glm::vec3 &fillColor, float trailFraction,
                     bool warning, bool flash, bool showPlus) const;
  void DrawSegmentBar(IUGuiRenderer &renderer, const GuiRect &box,
                      const char *label, float current, float maximum,
                      const glm::vec3 &fillColor, bool warning,
                      bool flash, bool showPlus, int segments) const;
  void DrawNumericCell(IUGuiRenderer &renderer, const GuiRect &box,
                       const char *label, float current, float maximum,
                       const glm::vec3 &accentColor, bool warning,
                       bool flash, bool showPlus) const;
  void DrawEffectPills(IUGuiRenderer &renderer, int startX, int y,
                       int maxWidth, bool alignRight) const;

  const GuiTheme *Theme{nullptr};
  UiLanguage Language{UiLanguage::English};
  HudVitalsLayout LayoutMode{HudVitalsLayout::BottomCenter};
  HudVitalsLayout EffectiveLayout{HudVitalsLayout::BottomCenter};
  HudVitalsStyle StyleMode{HudVitalsStyle::Segments};

  CreatureVitals Vitals{};
  HudVitalsStatusSnapshot Status{};
  bool HasData{false};
  bool HeadSubmerged{false};

  float LastHealth{-1.f};
  float DamageTrailHealth{100.f};
  float DamageTrailHoldSec{0.f};
  float DamageFlashSec{0.f};
  float AnimTimeSec{0.f};

  GuiRect HotbarRect{};
  GuiRect ClusterRect{};
  GuiRect RightWingRect{};
  int ViewportOffsetX{0};
  int ViewportOffsetY{0};
  int ViewportWidth{0};
  int ViewportHeight{0};
  int BottomCenterTopY{0};
  int BottomLeftTopY{0};
  int TopLeftStartY{0};
};

} // namespace cutum

#endif // HUD_VITALS_WIDGET_H
