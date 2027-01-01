#include "Gui/Widgets/HudVitalsWidget.h"

#include "Gui/Core/GuiTheme.h"
#include "Gui/Core/UiText.h"
#include "Gui/Interfaces/IUGuiRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace cutum
{

namespace
{

constexpr glm::vec4 kBackdropDark{0.035f, 0.045f, 0.06f, 0.84f};
constexpr glm::vec4 kBorderSubtle{0.42f, 0.46f, 0.54f, 0.65f};
constexpr glm::vec4 kTrackEmpty{0.10f, 0.12f, 0.16f, 0.78f};
constexpr glm::vec4 kDamageTrailColor{0.96f, 0.86f, 0.86f, 0.58f};

constexpr glm::vec3 kHealthColor{0.62f, 0.14f, 0.16f};
constexpr glm::vec3 kHealthFlashColor{0.90f, 0.11f, 0.11f};
constexpr glm::vec3 kFoodColor{0.42f, 0.48f, 0.14f};
constexpr glm::vec3 kWaterColor{0.10f, 0.38f, 0.62f};
constexpr glm::vec3 kFatigueColor{0.56f, 0.34f, 0.10f};
constexpr glm::vec3 kBreathColor{0.08f, 0.48f, 0.54f};
constexpr glm::vec3 kArmorColor{0.54f, 0.60f, 0.70f};
constexpr glm::vec3 kRegenColor{0.55f, 0.92f, 0.52f};

float Ratio01(float cur, float maximum) noexcept
{
  return maximum > 0.f ? std::clamp(cur / maximum, 0.f, 1.f) : 0.f;
}

const char *EffectDisplayName(UiLanguage lang, const char *id) noexcept
{
  if (!id || !*id)
  {
    return "";
  }
  if (std::strcmp(id, "bleed") == 0)
  {
    return UiText::Translate(lang, "Bleed");
  }
  if (std::strcmp(id, "slow") == 0)
  {
    return UiText::Translate(lang, "Slow");
  }
  return UiText::Translate(lang, id);
}

} // namespace

UHudVitalsWidget::UHudVitalsWidget(const GuiTheme *theme) : Theme(theme)
{
  SetVisible(false);
}

void UHudVitalsWidget::SetConfiguration(HudVitalsLayout layout,
                                        HudVitalsStyle style) noexcept
{
  LayoutMode = layout;
  StyleMode = style;
}

const char *UHudVitalsWidget::Tr(const char *key) const noexcept
{
  return UiText::Translate(Language, key);
}

bool UHudVitalsWidget::ShowBreath() const noexcept
{
  return HeadSubmerged || Vitals.breath < Vitals.maxBreath - 0.5f;
}

bool UHudVitalsWidget::ShowArmor() const noexcept
{
  return Vitals.armor > 0.5f;
}

float UHudVitalsWidget::WarningPulseAlpha() const noexcept
{
  return 0.45f + 0.50f * (0.5f + 0.5f * std::sin(AnimTimeSec * 6.0f));
}

void UHudVitalsWidget::SetVitalsData(bool survivalVisible,
                                     const CreatureVitals *vitals,
                                     bool headSubmerged,
                                     const HudVitalsStatusSnapshot &status,
                                     double dt) noexcept
{
  const float step = std::clamp(static_cast<float>(dt), 0.f, 0.25f);
  AnimTimeSec += step;
  if (AnimTimeSec > 6283.f)
  {
    AnimTimeSec -= 6283.f;
  }

  if (!survivalVisible || !vitals)
  {
    HasData = false;
    HeadSubmerged = false;
    LastHealth = -1.f;
    DamageFlashSec = 0.f;
    DamageTrailHoldSec = 0.f;
    SetVisible(false);
    return;
  }

  if (LastHealth < 0.f)
  {
    LastHealth = vitals->health;
    DamageTrailHealth = vitals->health;
  }
  else
  {
    if (vitals->health < LastHealth - 0.05f)
    {
      DamageFlashSec = 0.38f;
      DamageTrailHoldSec = 0.25f;
      DamageTrailHealth = std::max(DamageTrailHealth, LastHealth);
    }
    else if (vitals->health > DamageTrailHealth)
    {
      DamageTrailHealth = vitals->health;
    }
    LastHealth = vitals->health;
  }

  DamageFlashSec = std::max(0.f, DamageFlashSec - step);
  if (DamageTrailHoldSec > 0.f)
  {
    DamageTrailHoldSec = std::max(0.f, DamageTrailHoldSec - step);
  }
  else if (DamageTrailHealth > vitals->health)
  {
    const float drainSpeed = std::max(25.f, vitals->maxHealth * 0.45f);
    DamageTrailHealth =
        std::max(vitals->health, DamageTrailHealth - drainSpeed * step);
  }

  Vitals = *vitals;
  HeadSubmerged = headSubmerged;
  Status = status;
  HasData = true;
  SetVisible(true);
}

void UHudVitalsWidget::ComputeLayout(int offsetX, int offsetY, int viewportW,
                                     int viewportH, const GuiRect &hotbarRect,
                                     int rightReservedEdge,
                                     int topLeftStartY) noexcept
{
  ViewportOffsetX = offsetX;
  ViewportOffsetY = offsetY;
  ViewportWidth = viewportW;
  ViewportHeight = viewportH;
  HotbarRect = hotbarRect;
  TopLeftStartY = topLeftStartY;

  SetBounds({offsetX, offsetY, viewportW, viewportH});
  BottomCenterTopY = hotbarRect.Y;
  BottomLeftTopY = hotbarRect.Y;
  ClusterRect = {};
  RightWingRect = {};

  if (!Theme)
  {
    EffectiveLayout = LayoutMode;
    return;
  }

  const int pad = std::max(4, Theme->Padding);
  const int gap = std::max(3, pad / 2);
  const int font = std::max(10, Theme->FontSizeBody);
  const int rowH = font + std::max(6, pad * 3 / 4);
  const int compactRowH = font + std::max(4, pad / 2);
  const int effectH = Status.EffectCount > 0 ? (font + pad / 2 + gap) : 0;
  const int breathH = ShowBreath() ? (compactRowH + gap) : 0;

  // Determine whether BottomDock has enough horizontal wing room on both sides
  // of the primary hotbar; otherwise fall back cleanly to BottomCenter.
  EffectiveLayout = LayoutMode;
  if (LayoutMode == HudVitalsLayout::BottomDock)
  {
    const int minWingW = std::max(font * 10, 150);
    const int leftAvail = hotbarRect.X - (offsetX + pad * 2);
    const int rightAvail = rightReservedEdge - (hotbarRect.X + hotbarRect.W) - pad;
    if (leftAvail < minWingW || rightAvail < minWingW)
    {
      EffectiveLayout = HudVitalsLayout::BottomCenter;
    }
  }

  if (EffectiveLayout == HudVitalsLayout::BottomCenter)
  {
    int clusterW = std::max(220, hotbarRect.W);
    int clusterH = 0;
    if (StyleMode == HudVitalsStyle::UnitFrame)
    {
      clusterW = std::min(hotbarRect.W, std::max(font * 24, 340));
      const int headerH = font + pad / 2;
      const int hpH = std::max(font + 4, 18);
      const int needsH = std::max(font, 14);
      const int fatigueH = std::max(6, font / 2);
      clusterH = headerH + hpH + needsH + fatigueH + 4;
    }
    else if (StyleMode == HudVitalsStyle::Numeric)
    {
      clusterH = std::max(font * 2 + pad + 6, 42);
    }
    else // Bars or Segments
    {
      clusterH = rowH + gap + compactRowH;
    }
    const int x = hotbarRect.X + (hotbarRect.W - clusterW) / 2;
    const int y = hotbarRect.Y - pad - clusterH;
    ClusterRect = {x, y, clusterW, clusterH};
    if (HasData && IsVisible())
    {
      BottomCenterTopY = y - breathH - effectH;
    }
  }
  else if (EffectiveLayout == HudVitalsLayout::TopLeft)
  {
    const int x = offsetX + pad;
    const int y = topLeftStartY;
    int w = std::max(font * 13, 190);
    int h = 0;
    if (StyleMode == HudVitalsStyle::UnitFrame)
    {
      w = std::max(font * 15, 224);
      const int headerH = font + pad / 2;
      const int hpH = std::max(font + 6, 20);
      const int needsH = std::max(font + 2, 16);
      const int fatigueH = std::max(8, font * 2 / 3);
      h = headerH + hpH + needsH + fatigueH + 4;
    }
    else if (StyleMode == HudVitalsStyle::Numeric)
    {
      w = std::max(font * 14, 210);
      const int cellH = std::max(font * 2 + pad, 38);
      const int rows = (ShowArmor() || ShowBreath()) ? 3 : 2;
      h = rows * cellH + (rows - 1) * 2;
    }
    else // Bars or Segments
    {
      const int extraArmor = ShowArmor() ? (compactRowH + gap) : 0;
      const int extraBreath = ShowBreath() ? (compactRowH + gap) : 0;
      h = rowH + gap + (compactRowH + gap) * 3 - gap + extraArmor + extraBreath;
    }
    ClusterRect = {x, y, w, h};
  }
  else // EffectiveLayout == HudVitalsLayout::BottomDock
  {
    const int leftAvail = hotbarRect.X - (offsetX + pad * 2);
    const int rightAvail = rightReservedEdge - (hotbarRect.X + hotbarRect.W) - pad;
    const int maxWingW = StyleMode == HudVitalsStyle::Numeric
                             ? std::max(font * 15, 220)
                             : std::max(font * 14, 205);
    const int wingW = std::min({leftAvail, rightAvail, maxWingW});
    const int wingH = std::max(hotbarRect.H, rowH + gap + compactRowH);
    const int wingY = hotbarRect.Y + hotbarRect.H - wingH;
    ClusterRect = {hotbarRect.X - pad - wingW, wingY, wingW, wingH};
    RightWingRect = {hotbarRect.X + hotbarRect.W + pad, wingY, wingW, wingH};
    if (HasData && IsVisible())
    {
      BottomLeftTopY = wingY - effectH - pad;
      BottomCenterTopY = std::min(hotbarRect.Y, wingY);
    }
  }
}

void UHudVitalsWidget::DrawSingleBar(IUGuiRenderer &renderer, const GuiRect &box,
                                     const char *label, float current,
                                     float maximum, const glm::vec3 &fillColor,
                                     float trailFraction, bool warning,
                                     bool flash, bool showPlus) const
{
  if (box.W <= 2 || box.H <= 2)
  {
    return;
  }
  const float frac = Ratio01(current, maximum);
  renderer.DrawFilledRect(box, kBackdropDark);

  const int innerW = box.W - 2;
  const int innerH = box.H - 2;
  if (trailFraction > frac + 0.005f)
  {
    const int trailW = static_cast<int>(std::round(innerW * std::clamp(trailFraction, 0.f, 1.f)));
    if (trailW > 0)
    {
      renderer.DrawFilledRect({box.X + 1, box.Y + 1, trailW, innerH},
                              kDamageTrailColor);
    }
  }
  const int fillW = static_cast<int>(std::round(innerW * frac));
  if (fillW > 0)
  {
    renderer.DrawFilledRect({box.X + 1, box.Y + 1, fillW, innerH},
                            glm::vec4(fillColor, 0.94f));
  }

  glm::vec4 border = kBorderSubtle;
  if (flash)
  {
    border = glm::vec4(1.0f, 0.25f, 0.22f, 0.98f);
  }
  else if (warning)
  {
    border = glm::vec4(0.96f, 0.30f, 0.20f, WarningPulseAlpha());
  }
  renderer.DrawBorderRect(box, border, 1);

  const int padX = std::max(4, Theme->Padding / 2);
  const int textH = renderer.MeasureTextHeight();
  const int textY = box.Y + (box.H - textH) / 2;

  char valBuf[32];
  if (showPlus)
  {
    std::snprintf(valBuf, sizeof(valBuf), "+%.0f/%.0f", current, maximum);
  }
  else
  {
    std::snprintf(valBuf, sizeof(valBuf), "%.0f/%.0f", current, maximum);
  }
  const std::string valStr(valBuf);
  const int valW = renderer.MeasureTextWidth(valStr);
  const std::string labelStr(label ? label : "");
  const int labelW = renderer.MeasureTextWidth(labelStr);

  renderer.PushClipRect(box);
  if (labelW + valW + padX * 3 <= box.W)
  {
    renderer.DrawText(labelStr, box.X + padX, textY,
                      glm::vec3(0.94f, 0.96f, 0.99f));
    renderer.DrawText(valStr, box.X + box.W - padX - valW, textY,
                      showPlus ? kRegenColor : glm::vec3(1.f));
  }
  else
  {
    char shortBuf[40];
    std::snprintf(shortBuf, sizeof(shortBuf), "%s %.0f", label ? label : "",
                  current);
    renderer.DrawTextCenteredInRect(box, shortBuf, glm::vec3(1.f));
  }
  renderer.PopClipRect();
}

void UHudVitalsWidget::DrawSegmentBar(IUGuiRenderer &renderer,
                                      const GuiRect &box, const char *label,
                                      float current, float maximum,
                                      const glm::vec3 &fillColor, bool warning,
                                      bool flash, bool showPlus,
                                      int segments) const
{
  if (box.W <= 4 || box.H <= 4 || segments <= 0)
  {
    return;
  }
  renderer.DrawFilledRect(box, kBackdropDark);
  glm::vec4 border = kBorderSubtle;
  if (flash)
  {
    border = glm::vec4(1.0f, 0.25f, 0.22f, 0.98f);
  }
  else if (warning)
  {
    border = glm::vec4(0.96f, 0.30f, 0.20f, WarningPulseAlpha());
  }
  renderer.DrawBorderRect(box, border, 1);

  const int padX = std::max(4, Theme->Padding / 2);
  const std::string labelStr(label ? label : "");
  const int textH = renderer.MeasureTextHeight();
  const int textY = box.Y + (box.H - textH) / 2;
  const int labelReserve = std::min(box.W / 3,
                                    std::max(Theme->FontSizeBody * 3,
                                             renderer.MeasureTextWidth(labelStr) + padX));

  char numBuf[16];
  std::snprintf(numBuf, sizeof(numBuf), showPlus ? "+%.0f" : "%.0f", current);
  const std::string numStr(numBuf);
  const int numW = renderer.MeasureTextWidth(numStr);
  const bool drawNum = box.W - labelReserve - numW - padX * 3 >= segments * 6;
  const int numReserve = drawNum ? (numW + padX) : 0;

  renderer.PushClipRect(box);
  renderer.DrawText(labelStr, box.X + padX, textY,
                    glm::vec3(0.88f, 0.91f, 0.96f));
  if (drawNum)
  {
    renderer.DrawText(numStr, box.X + box.W - padX - numW, textY,
                      showPlus ? kRegenColor : glm::vec3(0.96f, 0.97f, 1.f));
  }

  const int trackX = box.X + padX + labelReserve;
  const int trackW = std::max(segments * 3, box.W - labelReserve - numReserve - padX * 2);
  const int cellH = std::max(6, box.H - 8);
  const int cellY = box.Y + (box.H - cellH) / 2;
  const int cellGap = 2;
  const float cellStep =
      static_cast<float>(trackW - cellGap * (segments - 1)) /
      static_cast<float>(segments);
  const float filledCells = Ratio01(current, maximum) * static_cast<float>(segments);

  for (int i = 0; i < segments; ++i)
  {
    const int cx = trackX + static_cast<int>(std::round(i * (cellStep + cellGap)));
    const int cw = std::max(2, static_cast<int>(std::round(cellStep)));
    renderer.DrawFilledRect({cx, cellY, cw, cellH}, kTrackEmpty);
    const float cellFill = std::clamp(filledCells - static_cast<float>(i), 0.f, 1.f);
    if (cellFill > 0.05f)
    {
      const int fw = std::max(1, static_cast<int>(std::round(cw * cellFill)));
      renderer.DrawFilledRect({cx, cellY, fw, cellH},
                              glm::vec4(fillColor, 0.96f));
    }
  }
  renderer.PopClipRect();
}

void UHudVitalsWidget::DrawNumericCell(IUGuiRenderer &renderer,
                                       const GuiRect &box, const char *label,
                                       float current, float maximum,
                                       const glm::vec3 &accentColor,
                                       bool warning, bool flash,
                                       bool showPlus) const
{
  if (box.W <= 4 || box.H <= 4)
  {
    return;
  }
  const glm::vec4 bg =
      flash ? glm::vec4(0.32f, 0.06f, 0.06f, 0.90f) : kBackdropDark;
  renderer.DrawFilledRect(box, bg);
  glm::vec4 border = kBorderSubtle;
  if (flash)
  {
    border = glm::vec4(1.0f, 0.25f, 0.22f, 0.98f);
  }
  else if (warning)
  {
    border = glm::vec4(0.96f, 0.30f, 0.20f, WarningPulseAlpha());
  }
  renderer.DrawBorderRect(box, border, 1);

  const int gaugeH = 3;
  const GuiRect track{box.X + 2, box.Y + box.H - gaugeH - 2, box.W - 4, gaugeH};
  renderer.DrawFilledRect(track, kTrackEmpty);
  const int fillW = static_cast<int>(std::round(track.W * Ratio01(current, maximum)));
  if (fillW > 0)
  {
    renderer.DrawFilledRect({track.X, track.Y, fillW, gaugeH},
                            glm::vec4(accentColor, 1.0f));
  }

  const float prevScale = renderer.GetTextScale();
  renderer.PushClipRect(box);

  // Micro label at top
  renderer.SetTextScale(prevScale * 0.72f);
  const int microH = std::max(8, renderer.MeasureTextHeight());
  const GuiRect labelRect{box.X + 2, box.Y + 2, box.W - 4, microH + 2};
  renderer.DrawTextCenteredInRect(labelRect, label ? label : "",
                                  glm::vec3(0.76f, 0.80f, 0.86f));

  // Crisp prominent numeral
  renderer.SetTextScale(prevScale * 1.12f);
  char valBuf[16];
  std::snprintf(valBuf, sizeof(valBuf), showPlus ? "+%.0f" : "%.0f", current);
  const int numTop = box.Y + microH + 2;
  const int numH = std::max(10, track.Y - numTop);
  const glm::vec3 numColor =
      flash || warning ? glm::vec3(1.0f, 0.38f, 0.34f)
      : showPlus       ? kRegenColor
                       : glm::vec3(0.97f, 0.98f, 1.0f);
  renderer.DrawTextCenteredInRect({box.X + 2, numTop, box.W - 4, numH}, valBuf,
                                  numColor);

  renderer.SetTextScale(prevScale);
  renderer.PopClipRect();
}

void UHudVitalsWidget::DrawEffectPills(IUGuiRenderer &renderer, int startX,
                                       int y, int maxWidth,
                                       bool alignRight) const
{
  if (Status.EffectCount == 0 || !Theme)
  {
    return;
  }
  const int pad = std::max(4, Theme->Padding / 2);
  const int gap = std::max(3, pad / 2);
  const float prevScale = renderer.GetTextScale();
  renderer.SetTextScale(prevScale * 0.85f);
  const int pillH = std::max(14, renderer.MeasureTextHeight() + 6);

  int cursorX = alignRight ? (startX + maxWidth) : startX;
  for (size_t i = 0; i < Status.EffectCount; ++i)
  {
    const auto &eff = Status.Effects[i];
    const char *name = EffectDisplayName(Language, eff.Id.data());
    char buf[48];
    const int secs = std::max(0, static_cast<int>(std::ceil(eff.RemainingSec)));
    if (eff.Stacks > 1)
    {
      std::snprintf(buf, sizeof(buf), "%s x%d %ds", name, eff.Stacks, secs);
    }
    else
    {
      std::snprintf(buf, sizeof(buf), "%s %ds", name, secs);
    }
    const std::string text(buf);
    const int pillW = renderer.MeasureTextWidth(text) + pad * 2;
    int px = cursorX;
    if (alignRight)
    {
      px = cursorX - pillW;
      if (px < startX)
      {
        break;
      }
      cursorX = px - gap;
    }
    else
    {
      if (px + pillW > startX + maxWidth)
      {
        break;
      }
      cursorX = px + pillW + gap;
    }
    const GuiRect pill{px, y, pillW, pillH};
    const glm::vec4 bg = eff.Harmful
                             ? glm::vec4(0.24f, 0.05f, 0.06f, 0.88f)
                             : glm::vec4(0.06f, 0.20f, 0.10f, 0.88f);
    const glm::vec4 brd = eff.Harmful
                              ? glm::vec4(0.85f, 0.25f, 0.25f, 0.85f)
                              : glm::vec4(0.35f, 0.82f, 0.45f, 0.85f);
    renderer.DrawFilledRect(pill, bg);
    renderer.DrawBorderRect(pill, brd, 1);
    renderer.DrawTextCenteredInRect(pill, text, glm::vec3(0.96f, 0.97f, 1.f));
  }
  renderer.SetTextScale(prevScale);
}

void UHudVitalsWidget::DrawBarsBottomCenter(IUGuiRenderer &renderer) const
{
  const int pad = std::max(4, Theme->Padding);
  const int gap = std::max(3, pad / 2);
  const int centerGap = std::max(gap * 2, Theme->HotbarSlotGap * 3);
  const int halfW = std::max(60, (ClusterRect.W - centerGap) / 2);
  const int leftX = ClusterRect.X;
  const int rightX = ClusterRect.X + ClusterRect.W - halfW;
  const int rowH = Theme->FontSizeBody + std::max(6, pad * 3 / 4);
  const int compactH = ClusterRect.H - rowH - gap;

  const bool hurt = DamageFlashSec > 0.f;
  const bool lowHp = Ratio01(Vitals.health, Vitals.maxHealth) < 0.25f;
  const bool lowFood = Ratio01(Vitals.satiety, Vitals.maxSatiety) < 0.20f;
  const bool lowWater = Ratio01(Vitals.thirst, Vitals.maxThirst) < 0.20f;
  const bool highFatigue = Ratio01(Vitals.fatigue, Vitals.maxFatigue) >= 0.75f;

  // Left half: HP (top) + Fatigue (bottom)
  int hpW = halfW;
  if (ShowArmor())
  {
    const int armorW = std::min(halfW / 3, std::max(Theme->FontSizeBody * 4, 62));
    hpW = std::max(60, halfW - armorW - gap);
    DrawSingleBar(renderer, {leftX + hpW + gap, ClusterRect.Y, armorW, rowH},
                  Tr("ARM"), Vitals.armor, 20.f, kArmorColor, 0.f, false, false,
                  false);
  }
  DrawSingleBar(renderer, {leftX, ClusterRect.Y, hpW, rowH},
                hurt ? Tr("Hit! HP") : Tr("HP"), Vitals.health, Vitals.maxHealth,
                hurt ? kHealthFlashColor : kHealthColor,
                Ratio01(DamageTrailHealth, Vitals.maxHealth), lowHp, hurt,
                Status.WellFedRegen);
  DrawSingleBar(renderer, {leftX, ClusterRect.Y + rowH + gap, halfW, compactH},
                Tr("Fatigue"), Vitals.fatigue, Vitals.maxFatigue, kFatigueColor,
                0.f, highFatigue, false, false);

  // Right half: Food (top) + Water (bottom)
  DrawSingleBar(renderer, {rightX, ClusterRect.Y, halfW, rowH}, Tr("Food"),
                Vitals.satiety, Vitals.maxSatiety, kFoodColor, 0.f, lowFood,
                false, false);
  DrawSingleBar(renderer, {rightX, ClusterRect.Y + rowH + gap, halfW, compactH},
                Tr("Water"), Vitals.thirst, Vitals.maxThirst, kWaterColor, 0.f,
                lowWater, false, false);

  // Contextual strip above: Breath (right) & active effects (left)
  int aboveY = ClusterRect.Y - gap;
  if (ShowBreath())
  {
    const int breathH = std::max(Theme->FontSizeBody + 4, compactH);
    aboveY -= breathH;
    const bool lowBreath = Ratio01(Vitals.breath, Vitals.maxBreath) < 0.25f;
    DrawSingleBar(renderer, {rightX, aboveY, halfW, breathH}, Tr("Breath"),
                  Vitals.breath, Vitals.maxBreath, kBreathColor, 0.f, lowBreath,
                  false, false);
    if (Status.EffectCount > 0)
    {
      DrawEffectPills(renderer, leftX, aboveY, halfW, false);
    }
  }
  else if (Status.EffectCount > 0)
  {
    const int pillH = Theme->FontSizeBody + 4;
    DrawEffectPills(renderer, leftX, aboveY - pillH, ClusterRect.W, false);
  }
}

void UHudVitalsWidget::DrawBarsTopLeft(IUGuiRenderer &renderer) const
{
  const int pad = std::max(4, Theme->Padding);
  const int gap = std::max(3, pad / 2);
  const int rowH = Theme->FontSizeBody + std::max(6, pad * 3 / 4);
  const int compactH = Theme->FontSizeBody + std::max(4, pad / 2);
  int y = ClusterRect.Y;

  const bool hurt = DamageFlashSec > 0.f;
  DrawSingleBar(renderer, {ClusterRect.X, y, ClusterRect.W, rowH},
                hurt ? Tr("Hit! HP") : Tr("HP"), Vitals.health, Vitals.maxHealth,
                hurt ? kHealthFlashColor : kHealthColor,
                Ratio01(DamageTrailHealth, Vitals.maxHealth),
                Ratio01(Vitals.health, Vitals.maxHealth) < 0.25f, hurt,
                Status.WellFedRegen);
  y += rowH + gap;

  if (ShowArmor())
  {
    DrawSingleBar(renderer, {ClusterRect.X, y, ClusterRect.W, compactH},
                  Tr("Armor"), Vitals.armor, 20.f, kArmorColor, 0.f, false,
                  false, false);
    y += compactH + gap;
  }
  DrawSingleBar(renderer, {ClusterRect.X, y, ClusterRect.W, compactH},
                Tr("Food"), Vitals.satiety, Vitals.maxSatiety, kFoodColor, 0.f,
                Ratio01(Vitals.satiety, Vitals.maxSatiety) < 0.20f, false,
                false);
  y += compactH + gap;
  DrawSingleBar(renderer, {ClusterRect.X, y, ClusterRect.W, compactH},
                Tr("Water"), Vitals.thirst, Vitals.maxThirst, kWaterColor, 0.f,
                Ratio01(Vitals.thirst, Vitals.maxThirst) < 0.20f, false, false);
  y += compactH + gap;
  DrawSingleBar(renderer, {ClusterRect.X, y, ClusterRect.W, compactH},
                Tr("Fatigue"), Vitals.fatigue, Vitals.maxFatigue, kFatigueColor,
                0.f, Ratio01(Vitals.fatigue, Vitals.maxFatigue) >= 0.75f, false,
                false);
  y += compactH + gap;
  if (ShowBreath())
  {
    DrawSingleBar(renderer, {ClusterRect.X, y, ClusterRect.W, compactH},
                  Tr("Breath"), Vitals.breath, Vitals.maxBreath, kBreathColor,
                  0.f, Ratio01(Vitals.breath, Vitals.maxBreath) < 0.25f, false,
                  false);
    y += compactH + gap;
  }
  if (Status.EffectCount > 0)
  {
    DrawEffectPills(renderer, ClusterRect.X, y, ClusterRect.W + 80, false);
  }
}

void UHudVitalsWidget::DrawBarsDock(IUGuiRenderer &renderer) const
{
  const int gap = std::max(3, Theme->Padding / 2);
  const int topH = (ClusterRect.H - gap) / 2;
  const int botH = ClusterRect.H - gap - topH;

  const bool hurt = DamageFlashSec > 0.f;
  int hpW = ClusterRect.W;
  if (ShowArmor())
  {
    const int armorW = std::min(ClusterRect.W / 3, std::max(Theme->FontSizeBody * 3, 56));
    hpW = std::max(56, ClusterRect.W - armorW - gap);
    DrawSingleBar(renderer,
                  {ClusterRect.X + hpW + gap, ClusterRect.Y, armorW, topH},
                  Tr("ARM"), Vitals.armor, 20.f, kArmorColor, 0.f, false, false,
                  false);
  }
  DrawSingleBar(renderer, {ClusterRect.X, ClusterRect.Y, hpW, topH},
                hurt ? Tr("Hit! HP") : Tr("HP"), Vitals.health, Vitals.maxHealth,
                hurt ? kHealthFlashColor : kHealthColor,
                Ratio01(DamageTrailHealth, Vitals.maxHealth),
                Ratio01(Vitals.health, Vitals.maxHealth) < 0.25f, hurt,
                Status.WellFedRegen);
  DrawSingleBar(renderer, {ClusterRect.X, ClusterRect.Y + topH + gap, ClusterRect.W, botH},
                Tr("Fatigue"), Vitals.fatigue, Vitals.maxFatigue, kFatigueColor,
                0.f, Ratio01(Vitals.fatigue, Vitals.maxFatigue) >= 0.75f, false,
                false);

  DrawSingleBar(renderer, {RightWingRect.X, RightWingRect.Y, RightWingRect.W, topH},
                Tr("Food"), Vitals.satiety, Vitals.maxSatiety, kFoodColor, 0.f,
                Ratio01(Vitals.satiety, Vitals.maxSatiety) < 0.20f, false,
                false);
  DrawSingleBar(renderer,
                {RightWingRect.X, RightWingRect.Y + topH + gap, RightWingRect.W, botH},
                Tr("Water"), Vitals.thirst, Vitals.maxThirst, kWaterColor, 0.f,
                Ratio01(Vitals.thirst, Vitals.maxThirst) < 0.20f, false, false);

  if (ShowBreath())
  {
    const int breathH = std::max(Theme->FontSizeBody + 4, botH);
    DrawSingleBar(renderer,
                  {RightWingRect.X, RightWingRect.Y - gap - breathH,
                   RightWingRect.W, breathH},
                  Tr("Breath"), Vitals.breath, Vitals.maxBreath, kBreathColor,
                  0.f, Ratio01(Vitals.breath, Vitals.maxBreath) < 0.25f, false,
                  false);
  }
  if (Status.EffectCount > 0)
  {
    const int pillH = Theme->FontSizeBody + 4;
    DrawEffectPills(renderer, ClusterRect.X, ClusterRect.Y - gap - pillH,
                    ClusterRect.W + 40, false);
  }
}

void UHudVitalsWidget::DrawSegmentsBottomCenter(IUGuiRenderer &renderer) const
{
  const int pad = std::max(4, Theme->Padding);
  const int gap = std::max(3, pad / 2);
  const int centerGap = std::max(gap * 2, Theme->HotbarSlotGap * 3);
  const int halfW = std::max(60, (ClusterRect.W - centerGap) / 2);
  const int leftX = ClusterRect.X;
  const int rightX = ClusterRect.X + ClusterRect.W - halfW;
  const int rowH = Theme->FontSizeBody + std::max(6, pad * 3 / 4);
  const int compactH = ClusterRect.H - rowH - gap;

  const bool hurt = DamageFlashSec > 0.f;
  int hpW = halfW;
  if (ShowArmor())
  {
    const int armorW = std::min(halfW / 3, std::max(Theme->FontSizeBody * 4, 62));
    hpW = std::max(60, halfW - armorW - gap);
    DrawSegmentBar(renderer, {leftX + hpW + gap, ClusterRect.Y, armorW, rowH},
                   Tr("ARM"), Vitals.armor, 20.f, kArmorColor, false, false,
                   false, 5);
  }
  DrawSegmentBar(renderer, {leftX, ClusterRect.Y, hpW, rowH},
                 hurt ? Tr("Hit! HP") : Tr("HP"), Vitals.health, Vitals.maxHealth,
                 hurt ? kHealthFlashColor : kHealthColor,
                 Ratio01(Vitals.health, Vitals.maxHealth) < 0.25f, hurt,
                 Status.WellFedRegen, 10);
  DrawSegmentBar(renderer, {leftX, ClusterRect.Y + rowH + gap, halfW, compactH},
                 Tr("Fatigue"), Vitals.fatigue, Vitals.maxFatigue, kFatigueColor,
                 Ratio01(Vitals.fatigue, Vitals.maxFatigue) >= 0.75f, false,
                 false, 10);

  DrawSegmentBar(renderer, {rightX, ClusterRect.Y, halfW, rowH}, Tr("Food"),
                 Vitals.satiety, Vitals.maxSatiety, kFoodColor,
                 Ratio01(Vitals.satiety, Vitals.maxSatiety) < 0.20f, false,
                 false, 10);
  DrawSegmentBar(renderer, {rightX, ClusterRect.Y + rowH + gap, halfW, compactH},
                 Tr("Water"), Vitals.thirst, Vitals.maxThirst, kWaterColor,
                 Ratio01(Vitals.thirst, Vitals.maxThirst) < 0.20f, false, false,
                 10);

  int aboveY = ClusterRect.Y - gap;
  if (ShowBreath())
  {
    const int breathH = std::max(Theme->FontSizeBody + 4, compactH);
    aboveY -= breathH;
    DrawSegmentBar(renderer, {rightX, aboveY, halfW, breathH}, Tr("Breath"),
                   Vitals.breath, Vitals.maxBreath, kBreathColor,
                   Ratio01(Vitals.breath, Vitals.maxBreath) < 0.25f, false,
                   false, 10);
    if (Status.EffectCount > 0)
    {
      DrawEffectPills(renderer, leftX, aboveY, halfW, false);
    }
  }
  else if (Status.EffectCount > 0)
  {
    const int pillH = Theme->FontSizeBody + 4;
    DrawEffectPills(renderer, leftX, aboveY - pillH, ClusterRect.W, false);
  }
}

void UHudVitalsWidget::DrawSegmentsTopLeft(IUGuiRenderer &renderer) const
{
  const int pad = std::max(4, Theme->Padding);
  const int gap = std::max(3, pad / 2);
  const int rowH = Theme->FontSizeBody + std::max(6, pad * 3 / 4);
  const int compactH = Theme->FontSizeBody + std::max(4, pad / 2);
  int y = ClusterRect.Y;

  const bool hurt = DamageFlashSec > 0.f;
  DrawSegmentBar(renderer, {ClusterRect.X, y, ClusterRect.W, rowH},
                 hurt ? Tr("Hit! HP") : Tr("HP"), Vitals.health, Vitals.maxHealth,
                 hurt ? kHealthFlashColor : kHealthColor,
                 Ratio01(Vitals.health, Vitals.maxHealth) < 0.25f, hurt,
                 Status.WellFedRegen, 10);
  y += rowH + gap;
  if (ShowArmor())
  {
    DrawSegmentBar(renderer, {ClusterRect.X, y, ClusterRect.W, compactH},
                   Tr("Armor"), Vitals.armor, 20.f, kArmorColor, false, false,
                   false, 10);
    y += compactH + gap;
  }
  DrawSegmentBar(renderer, {ClusterRect.X, y, ClusterRect.W, compactH},
                 Tr("Food"), Vitals.satiety, Vitals.maxSatiety, kFoodColor,
                 Ratio01(Vitals.satiety, Vitals.maxSatiety) < 0.20f, false,
                 false, 10);
  y += compactH + gap;
  DrawSegmentBar(renderer, {ClusterRect.X, y, ClusterRect.W, compactH},
                 Tr("Water"), Vitals.thirst, Vitals.maxThirst, kWaterColor,
                 Ratio01(Vitals.thirst, Vitals.maxThirst) < 0.20f, false, false,
                 10);
  y += compactH + gap;
  DrawSegmentBar(renderer, {ClusterRect.X, y, ClusterRect.W, compactH},
                 Tr("Fatigue"), Vitals.fatigue, Vitals.maxFatigue, kFatigueColor,
                 Ratio01(Vitals.fatigue, Vitals.maxFatigue) >= 0.75f, false,
                 false, 10);
  y += compactH + gap;
  if (ShowBreath())
  {
    DrawSegmentBar(renderer, {ClusterRect.X, y, ClusterRect.W, compactH},
                   Tr("Breath"), Vitals.breath, Vitals.maxBreath, kBreathColor,
                   Ratio01(Vitals.breath, Vitals.maxBreath) < 0.25f, false,
                   false, 10);
    y += compactH + gap;
  }
  if (Status.EffectCount > 0)
  {
    DrawEffectPills(renderer, ClusterRect.X, y, ClusterRect.W + 80, false);
  }
}

void UHudVitalsWidget::DrawSegmentsDock(IUGuiRenderer &renderer) const
{
  const int gap = std::max(3, Theme->Padding / 2);
  const int topH = (ClusterRect.H - gap) / 2;
  const int botH = ClusterRect.H - gap - topH;
  const bool hurt = DamageFlashSec > 0.f;

  DrawSegmentBar(renderer, {ClusterRect.X, ClusterRect.Y, ClusterRect.W, topH},
                 hurt ? Tr("Hit! HP") : Tr("HP"), Vitals.health, Vitals.maxHealth,
                 hurt ? kHealthFlashColor : kHealthColor,
                 Ratio01(Vitals.health, Vitals.maxHealth) < 0.25f, hurt,
                 Status.WellFedRegen, 10);
  DrawSegmentBar(renderer,
                 {ClusterRect.X, ClusterRect.Y + topH + gap, ClusterRect.W, botH},
                 Tr("Fatigue"), Vitals.fatigue, Vitals.maxFatigue, kFatigueColor,
                 Ratio01(Vitals.fatigue, Vitals.maxFatigue) >= 0.75f, false,
                 false, 10);

  DrawSegmentBar(renderer,
                 {RightWingRect.X, RightWingRect.Y, RightWingRect.W, topH},
                 Tr("Food"), Vitals.satiety, Vitals.maxSatiety, kFoodColor,
                 Ratio01(Vitals.satiety, Vitals.maxSatiety) < 0.20f, false,
                 false, 10);
  DrawSegmentBar(renderer,
                 {RightWingRect.X, RightWingRect.Y + topH + gap, RightWingRect.W, botH},
                 Tr("Water"), Vitals.thirst, Vitals.maxThirst, kWaterColor,
                 Ratio01(Vitals.thirst, Vitals.maxThirst) < 0.20f, false, false,
                 10);
  if (ShowArmor())
  {
    const int armorH = std::max(Theme->FontSizeBody + 4, botH);
    DrawSegmentBar(renderer,
                   {ClusterRect.X, ClusterRect.Y - gap - armorH, ClusterRect.W,
                    armorH},
                   Tr("Armor"), Vitals.armor, 20.f, kArmorColor, false, false,
                   false, 10);
  }
  if (ShowBreath())
  {
    const int breathH = std::max(Theme->FontSizeBody + 4, botH);
    DrawSegmentBar(renderer,
                   {RightWingRect.X, RightWingRect.Y - gap - breathH,
                    RightWingRect.W, breathH},
                   Tr("Breath"), Vitals.breath, Vitals.maxBreath, kBreathColor,
                   Ratio01(Vitals.breath, Vitals.maxBreath) < 0.25f, false,
                   false, 10);
  }
  if (Status.EffectCount > 0)
  {
    const int pillH = Theme->FontSizeBody + 4;
    const int extraY = ShowArmor() ? (std::max(Theme->FontSizeBody + 4, botH) + gap) : 0;
    DrawEffectPills(renderer, ClusterRect.X, ClusterRect.Y - extraY - gap - pillH,
                    ClusterRect.W + 40, false);
  }
}

void UHudVitalsWidget::DrawUnitFrameCard(IUGuiRenderer &renderer,
                                         const GuiRect &card,
                                         bool effectsBelow) const
{
  const int pad = std::max(4, Theme->Padding / 2);
  const int gap = std::max(3, pad / 2);
  const int font = std::max(10, Theme->FontSizeBody);
  const bool hurt = DamageFlashSec > 0.f;
  const bool lowHp = Ratio01(Vitals.health, Vitals.maxHealth) < 0.25f;

  renderer.DrawFilledRect(card, kBackdropDark);

  const int innerX = card.X + 1;
  const int innerW = std::max(1, card.W - 2);
  const int headerH = font + pad;
  const int fatigueH = std::max(6, font / 2);
  const int remainH = std::max(16, card.H - 2 - headerH - fatigueH);
  const int hpH = remainH * 58 / 100;
  const int needsH = remainH - hpH;

  // Header strip: player name (left) + Armor & HP readout (right)
  const GuiRect header{innerX, card.Y + 1, innerW, headerH};
  renderer.DrawFilledRect(header, glm::vec4(0.08f, 0.10f, 0.14f, 0.92f));
  const char *name = Status.PlayerName[0] ? Status.PlayerName.data() : Tr("Player");
  const float prevScale = renderer.GetTextScale();
  renderer.SetTextScale(prevScale * 0.85f);
  const int hdrTextH = renderer.MeasureTextHeight();
  const int hdrTextY = header.Y + (header.H - hdrTextH) / 2;

  char rhsBuf[48];
  if (ShowArmor())
  {
    std::snprintf(rhsBuf, sizeof(rhsBuf), "%s %.0f  %s%.0f/%.0f", Tr("ARM"),
                  Vitals.armor, Status.WellFedRegen ? "+" : "", Vitals.health,
                  Vitals.maxHealth);
  }
  else
  {
    std::snprintf(rhsBuf, sizeof(rhsBuf), "%s%.0f/%.0f",
                  Status.WellFedRegen ? "+" : "", Vitals.health,
                  Vitals.maxHealth);
  }
  const std::string rhsStr(rhsBuf);
  const int rhsW = renderer.MeasureTextWidth(rhsStr);
  renderer.PushClipRect(header);
  renderer.DrawText(name, header.X + pad, hdrTextY, glm::vec3(0.92f, 0.95f, 1.f));
  renderer.DrawText(rhsStr, header.X + header.W - pad - rhsW, hdrTextY,
                    hurt ? glm::vec3(1.f, 0.35f, 0.30f)
                    : Status.WellFedRegen ? kRegenColor
                                          : glm::vec3(0.96f, 0.97f, 1.f));
  renderer.PopClipRect();
  renderer.SetTextScale(prevScale);

  // Thick primary HP bar with damage trail
  const int hpY = header.Y + header.H;
  const GuiRect hpRect{innerX, hpY, innerW, hpH};
  renderer.DrawFilledRect(hpRect, kTrackEmpty);
  const float hpFrac = Ratio01(Vitals.health, Vitals.maxHealth);
  const float trailFrac = Ratio01(DamageTrailHealth, Vitals.maxHealth);
  if (trailFrac > hpFrac + 0.005f)
  {
    const int tw = static_cast<int>(std::round(innerW * trailFrac));
    if (tw > 0)
    {
      renderer.DrawFilledRect({hpRect.X, hpRect.Y, tw, hpRect.H},
                              kDamageTrailColor);
    }
  }
  const int hpFillW = static_cast<int>(std::round(innerW * hpFrac));
  if (hpFillW > 0)
  {
    renderer.DrawFilledRect({hpRect.X, hpRect.Y, hpFillW, hpRect.H},
                            glm::vec4(hurt ? kHealthFlashColor : kHealthColor, 0.96f));
  }
  if (hurt)
  {
    renderer.DrawTextCenteredInRect(hpRect, Tr("Hit! HP"), glm::vec3(1.f));
  }

  // Split flush Food | Water strip
  const int needsY = hpY + hpH;
  const int leftNeedW = innerW / 2;
  const int rightNeedW = innerW - leftNeedW - 1;
  const GuiRect foodRect{innerX, needsY, leftNeedW, needsH};
  const GuiRect waterRect{innerX + leftNeedW + 1, needsY, rightNeedW, needsH};
  renderer.DrawFilledRect(foodRect, kTrackEmpty);
  renderer.DrawFilledRect(waterRect, kTrackEmpty);
  const int foodFill = static_cast<int>(
      std::round(foodRect.W * Ratio01(Vitals.satiety, Vitals.maxSatiety)));
  const int waterFill = static_cast<int>(
      std::round(waterRect.W * Ratio01(Vitals.thirst, Vitals.maxThirst)));
  if (foodFill > 0)
  {
    renderer.DrawFilledRect({foodRect.X, foodRect.Y, foodFill, foodRect.H},
                            glm::vec4(kFoodColor, 0.94f));
  }
  if (waterFill > 0)
  {
    renderer.DrawFilledRect({waterRect.X, waterRect.Y, waterFill, waterRect.H},
                            glm::vec4(kWaterColor, 0.94f));
  }
  renderer.DrawFilledRect({innerX + leftNeedW, needsY, 1, needsH},
                          glm::vec4(0.03f, 0.04f, 0.06f, 0.95f));
  renderer.SetTextScale(prevScale * 0.78f);
  char foodBuf[24];
  char waterBuf[24];
  std::snprintf(foodBuf, sizeof(foodBuf), "%s %.0f", Tr("Food"), Vitals.satiety);
  std::snprintf(waterBuf, sizeof(waterBuf), "%s %.0f", Tr("Water"), Vitals.thirst);
  renderer.PushClipRect(foodRect);
  renderer.DrawTextCenteredInRect(foodRect, foodBuf, glm::vec3(0.95f));
  renderer.PopClipRect();
  renderer.PushClipRect(waterRect);
  renderer.DrawTextCenteredInRect(waterRect, waterBuf, glm::vec3(0.95f));
  renderer.PopClipRect();
  renderer.SetTextScale(prevScale);

  // Flush bottom Fatigue hairline gauge
  const int fatY = needsY + needsH;
  const GuiRect fatRect{innerX, fatY, innerW, fatigueH};
  renderer.DrawFilledRect(fatRect, glm::vec4(0.05f, 0.06f, 0.08f, 0.95f));
  const int fatFill = static_cast<int>(
      std::round(fatRect.W * Ratio01(Vitals.fatigue, Vitals.maxFatigue)));
  if (fatFill > 0)
  {
    renderer.DrawFilledRect({fatRect.X, fatRect.Y, fatFill, fatRect.H},
                            glm::vec4(kFatigueColor, 0.95f));
  }

  // Outer frame border (pulses when HP critical or hit)
  glm::vec4 border = kBorderSubtle;
  if (hurt)
  {
    border = glm::vec4(1.0f, 0.25f, 0.22f, 0.98f);
  }
  else if (lowHp || Ratio01(Vitals.satiety, Vitals.maxSatiety) < 0.20f ||
           Ratio01(Vitals.thirst, Vitals.maxThirst) < 0.20f)
  {
    border = glm::vec4(0.96f, 0.30f, 0.20f, WarningPulseAlpha());
  }
  renderer.DrawBorderRect(card, border, 1);

  // Contextual Breath bar + Effect pills
  const int breathH = font + std::max(4, pad);
  if (effectsBelow)
  {
    int curY = card.Y + card.H + gap;
    if (ShowBreath())
    {
      DrawSingleBar(renderer, {card.X, curY, card.W, breathH}, Tr("Breath"),
                    Vitals.breath, Vitals.maxBreath, kBreathColor, 0.f,
                    Ratio01(Vitals.breath, Vitals.maxBreath) < 0.25f, false,
                    false);
      curY += breathH + gap;
    }
    if (Status.EffectCount > 0)
    {
      DrawEffectPills(renderer, card.X, curY, card.W + 80, false);
    }
  }
  else
  {
    int curY = card.Y - gap;
    if (ShowBreath())
    {
      curY -= breathH;
      DrawSingleBar(renderer, {card.X, curY, card.W, breathH}, Tr("Breath"),
                    Vitals.breath, Vitals.maxBreath, kBreathColor, 0.f,
                    Ratio01(Vitals.breath, Vitals.maxBreath) < 0.25f, false,
                    false);
      curY -= gap;
    }
    if (Status.EffectCount > 0)
    {
      const int pillH = font + 4;
      DrawEffectPills(renderer, card.X, curY - pillH, card.W + 60, false);
    }
  }
}

void UHudVitalsWidget::DrawNumericStrip(IUGuiRenderer &renderer,
                                        const GuiRect &strip,
                                        bool twoColumnGrid) const
{
  struct CellData
  {
    const char *label;
    float cur;
    float maxVal;
    glm::vec3 color;
    bool warn;
    bool flash;
    bool plus;
  };
  CellData cells[6]{};
  int count = 0;
  const bool hurt = DamageFlashSec > 0.f;
  cells[count++] = {hurt ? Tr("Hit! HP") : Tr("HP"),
                    Vitals.health,
                    Vitals.maxHealth,
                    hurt ? kHealthFlashColor : kHealthColor,
                    Ratio01(Vitals.health, Vitals.maxHealth) < 0.25f,
                    hurt,
                    Status.WellFedRegen};
  if (ShowArmor())
  {
    cells[count++] = {Tr("ARM"), Vitals.armor, 20.f, kArmorColor, false, false,
                      false};
  }
  cells[count++] = {Tr("Food"),
                    Vitals.satiety,
                    Vitals.maxSatiety,
                    kFoodColor,
                    Ratio01(Vitals.satiety, Vitals.maxSatiety) < 0.20f,
                    false,
                    false};
  cells[count++] = {Tr("Water"),
                    Vitals.thirst,
                    Vitals.maxThirst,
                    kWaterColor,
                    Ratio01(Vitals.thirst, Vitals.maxThirst) < 0.20f,
                    false,
                    false};
  cells[count++] = {Tr("Fatigue"),
                    Vitals.fatigue,
                    Vitals.maxFatigue,
                    kFatigueColor,
                    Ratio01(Vitals.fatigue, Vitals.maxFatigue) >= 0.75f,
                    false,
                    false};
  if (ShowBreath())
  {
    cells[count++] = {Tr("Breath"),
                      Vitals.breath,
                      Vitals.maxBreath,
                      kBreathColor,
                      Ratio01(Vitals.breath, Vitals.maxBreath) < 0.25f,
                      false,
                      false};
  }

  const int gap = 2;
  if (twoColumnGrid)
  {
    const int cols = 2;
    const int rows = (count + cols - 1) / cols;
    const int cellW = (strip.W - gap) / cols;
    const int cellH = std::max(24, (strip.H - (rows - 1) * gap) / std::max(1, rows));
    for (int i = 0; i < count; ++i)
    {
      const int r = i / cols;
      const int c = i % cols;
      const int cx = strip.X + c * (cellW + gap);
      const int cy = strip.Y + r * (cellH + gap);
      DrawNumericCell(renderer, {cx, cy, cellW, cellH}, cells[i].label,
                      cells[i].cur, cells[i].maxVal, cells[i].color,
                      cells[i].warn, cells[i].flash, cells[i].plus);
    }
    if (Status.EffectCount > 0)
    {
      DrawEffectPills(renderer, strip.X, strip.Y + strip.H + 4, strip.W + 80,
                      false);
    }
    return;
  }

  const int cellW = std::max(40, (strip.W - gap * (count - 1)) / std::max(1, count));
  const int totalW = cellW * count + gap * (count - 1);
  const int startX = strip.X + (strip.W - totalW) / 2;
  for (int i = 0; i < count; ++i)
  {
    DrawNumericCell(renderer, {startX + i * (cellW + gap), strip.Y, cellW, strip.H},
                    cells[i].label, cells[i].cur, cells[i].maxVal,
                    cells[i].color, cells[i].warn, cells[i].flash,
                    cells[i].plus);
  }
  if (Status.EffectCount > 0)
  {
    const int pillH = Theme->FontSizeBody + 4;
    DrawEffectPills(renderer, startX, strip.Y - 4 - pillH, totalW, false);
  }
}

void UHudVitalsWidget::DrawNumericDock(IUGuiRenderer &renderer) const
{
  const int gap = 2;
  const bool hurt = DamageFlashSec > 0.f;

  // Left wing: HP | ARM* | Fatigue
  const int leftCount = ShowArmor() ? 3 : 2;
  const int leftCellW = (ClusterRect.W - gap * (leftCount - 1)) / leftCount;
  int lx = ClusterRect.X;
  DrawNumericCell(renderer, {lx, ClusterRect.Y, leftCellW, ClusterRect.H},
                  hurt ? Tr("Hit! HP") : Tr("HP"), Vitals.health,
                  Vitals.maxHealth, hurt ? kHealthFlashColor : kHealthColor,
                  Ratio01(Vitals.health, Vitals.maxHealth) < 0.25f, hurt,
                  Status.WellFedRegen);
  lx += leftCellW + gap;
  if (ShowArmor())
  {
    DrawNumericCell(renderer, {lx, ClusterRect.Y, leftCellW, ClusterRect.H},
                    Tr("ARM"), Vitals.armor, 20.f, kArmorColor, false, false,
                    false);
    lx += leftCellW + gap;
  }
  DrawNumericCell(
      renderer,
      {lx, ClusterRect.Y, ClusterRect.X + ClusterRect.W - lx, ClusterRect.H},
      Tr("Fatigue"), Vitals.fatigue, Vitals.maxFatigue, kFatigueColor,
      Ratio01(Vitals.fatigue, Vitals.maxFatigue) >= 0.75f, false, false);

  // Right wing: Food | Water | Breath*
  const int rightCount = ShowBreath() ? 3 : 2;
  const int rightCellW = (RightWingRect.W - gap * (rightCount - 1)) / rightCount;
  int rx = RightWingRect.X;
  DrawNumericCell(renderer, {rx, RightWingRect.Y, rightCellW, RightWingRect.H},
                  Tr("Food"), Vitals.satiety, Vitals.maxSatiety, kFoodColor,
                  Ratio01(Vitals.satiety, Vitals.maxSatiety) < 0.20f, false,
                  false);
  rx += rightCellW + gap;
  DrawNumericCell(
      renderer,
      {rx, RightWingRect.Y,
       ShowBreath() ? rightCellW : (RightWingRect.X + RightWingRect.W - rx),
       RightWingRect.H},
      Tr("Water"), Vitals.thirst, Vitals.maxThirst, kWaterColor,
      Ratio01(Vitals.thirst, Vitals.maxThirst) < 0.20f, false, false);
  if (ShowBreath())
  {
    rx += rightCellW + gap;
    DrawNumericCell(
        renderer,
        {rx, RightWingRect.Y, RightWingRect.X + RightWingRect.W - rx,
         RightWingRect.H},
        Tr("Breath"), Vitals.breath, Vitals.maxBreath, kBreathColor,
        Ratio01(Vitals.breath, Vitals.maxBreath) < 0.25f, false, false);
  }

  if (Status.EffectCount > 0)
  {
    const int pillH = Theme->FontSizeBody + 4;
    DrawEffectPills(renderer, ClusterRect.X, ClusterRect.Y - 4 - pillH,
                    ClusterRect.W + 40, false);
  }
}

void UHudVitalsWidget::Draw(IUGuiRenderer &renderer)
{
  if (!IsVisible() || !HasData || !Theme)
  {
    return;
  }

  switch (StyleMode)
  {
  case HudVitalsStyle::Segments:
    if (EffectiveLayout == HudVitalsLayout::TopLeft)
    {
      DrawSegmentsTopLeft(renderer);
    }
    else if (EffectiveLayout == HudVitalsLayout::BottomDock)
    {
      DrawSegmentsDock(renderer);
    }
    else
    {
      DrawSegmentsBottomCenter(renderer);
    }
    break;

  case HudVitalsStyle::UnitFrame:
    if (EffectiveLayout == HudVitalsLayout::BottomDock)
    {
      // In BottomDock + UnitFrame, place the player unit card in the left wing
      // and a clean sustenance strip in the right wing.
      DrawUnitFrameCard(renderer, ClusterRect, false);
      const int gap = std::max(3, Theme->Padding / 2);
      const int topH = (RightWingRect.H - gap) / 2;
      const int botH = RightWingRect.H - gap - topH;
      DrawSingleBar(renderer,
                    {RightWingRect.X, RightWingRect.Y, RightWingRect.W, topH},
                    Tr("Food"), Vitals.satiety, Vitals.maxSatiety, kFoodColor,
                    0.f, Ratio01(Vitals.satiety, Vitals.maxSatiety) < 0.20f,
                    false, false);
      DrawSingleBar(renderer,
                    {RightWingRect.X, RightWingRect.Y + topH + gap,
                     RightWingRect.W, botH},
                    Tr("Water"), Vitals.thirst, Vitals.maxThirst, kWaterColor,
                    0.f, Ratio01(Vitals.thirst, Vitals.maxThirst) < 0.20f,
                    false, false);
    }
    else
    {
      DrawUnitFrameCard(renderer, ClusterRect,
                        EffectiveLayout == HudVitalsLayout::TopLeft);
    }
    break;

  case HudVitalsStyle::Numeric:
    if (EffectiveLayout == HudVitalsLayout::BottomDock)
    {
      DrawNumericDock(renderer);
    }
    else
    {
      DrawNumericStrip(renderer, ClusterRect,
                       EffectiveLayout == HudVitalsLayout::TopLeft);
    }
    break;

  case HudVitalsStyle::Bars:
  default:
    if (EffectiveLayout == HudVitalsLayout::TopLeft)
    {
      DrawBarsTopLeft(renderer);
    }
    else if (EffectiveLayout == HudVitalsLayout::BottomDock)
    {
      DrawBarsDock(renderer);
    }
    else
    {
      DrawBarsBottomCenter(renderer);
    }
    break;
  }
}

} // namespace cutum
