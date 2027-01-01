#include "Gui/Screens/CharacterSheetScreen.h"
#include "Core/Utf8Util.h"
#include "Creatures/Core/RoleAppearancePreset.h"
#include "Creatures/Visual/WornEquipmentDrawer.h"
#include "Game/Inventory/SlotInteraction.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Interfaces/IUCharacterStatsViewModel.h"
#include "Gui/Interfaces/IUGuiIconSource.h"
#include "Gui/Layout/GuiTooltipLayout.h"
#include "Gui/Layout/PlayerWindowLayout.h"
#include "Gui/Preview/CreaturePreviewRenderer.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiPreviewViewport.h"
#include "Gui/Widgets/GuiScrollView.h"
#include "Gui/Widgets/GuiSlot.h"
#include "Gui/Widgets/GuiTabBar.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "Gui/Widgets/GuiWindow.h"
#include "Items/ItemDefinition.h"
#include "Items/ItemDefinitionStorage.h"
#include "Render/Textures/GlTextureOwner.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace cutum
{

namespace
{

bool PointInBounds(int x, int y, const GuiRect &b)
{
  return x >= b.X && y >= b.Y && x < b.X + b.W && y < b.Y + b.H;
}

} // namespace

bool UCharacterSheetScreen::PickBackpackSlot(int x, int y, size_t &slot) const
{
  if (!Root || !Visible || Section > 1 || RecoveryMode)
    return false;
  for (size_t i = 0; i < Widgets.BagSlots.size(); ++i)
    if (Widgets.BagSlots[i]->IsVisible() &&
        Widgets.BagSlots[i]->GetBounds().Contains(x, y))
    {
      slot = i;
      return true;
    }
  return false;
}

void UCharacterSheetScreen::Relayout()
{
  if (Root)
    Relayout(Widgets, *Root, ViewportW, ViewportH);
}

void UCharacterSheetScreen::Relayout(PageWidgets &page, UGuiWidget &root,
                                     int width, int height)
{
  root.SetBounds({0, 0, width, height});
  const int pad = Scaled(8), line = Scaled(24), tabH = Scaled(32);
  const int headerGap = std::max(2, pad / 2);
  const int w = std::max(300, std::min(width - pad * 2, Scaled(1080)));
  const int h = std::max(300, std::min(height - pad * 2, Scaled(660)));
  page.Window->SetBounds({(width - w) / 2, (height - h) / 2, w, h});
  auto c = page.Window->GetClientArea();
  page.BodyPanel->SetBounds(c);
  const bool wideLayout = c.W >= Scaled(740);
  const int toggleW = std::min(Scaled(125), std::max(Scaled(60), c.W / 4));
  page.AppearanceToggle->SetVisible(true);
  page.AppearanceToggle->SetBounds(
      {c.X + c.W - pad - toggleW, c.Y + pad, toggleW, line});
  page.TitleMeta->SetBounds(
      {c.X + pad, c.Y + pad, std::max(20, c.W - pad * 3 - toggleW), line});
  page.ModeLabel->SetBounds(
      {c.X + pad, c.Y + pad + line + headerGap, c.W - pad * 2, line});
  page.Sections->SetBounds(
      {c.X + pad, c.Y + pad + (line + headerGap) * 2, c.W - pad * 2, tabH});
  const auto shared = PlayerWindowLayout::Compute(
      width, height, Metrics, GetContentOffsetX(), GetContentOffsetY());
  if (Hosted)
  {
    page.Window->SetChromeVisible(false);
    page.Window->SetBounds(shared.Body);
    page.BodyPanel->SetBounds(shared.Body);
    page.TitleMeta->SetVisible(false);
    page.ModeLabel->SetVisible(false);
    page.Sections->SetVisible(false);
    page.AppearanceToggle->SetVisible(false);
  }
  const int top = Hosted ? shared.Body.Y
                         : c.Y + pad + (line + headerGap) * 2 + tabH + pad;
  const int contentH =
      Hosted ? shared.Body.H : std::max(100, c.Y + c.H - top - pad);
  const int dollW = Hosted ? shared.Preview.W
                           : ((wideLayout || Section == 1 || Section == 3)
                                  ? std::min(Scaled(320), c.W / 3)
                                  : 0);
  const int mainX = Hosted ? shared.Content.X
                           : c.X + pad + (dollW ? dollW + pad : 0),
            mainW = Hosted ? shared.Content.W
                           : c.W - pad * 2 - (dollW ? dollW + pad : 0);
  page.DollPanel->SetVisible(dollW > 0 || Section == 3);
  page.DollPanel->SetBounds(
      Hosted ? shared.Preview
             : GuiRect{c.X + pad, top, dollW ? dollW : c.W / 3, contentH});
  const bool bagVisible = Section < 2;
  const bool deleteVisible =
      bagVisible && Stats &&
      Stats->GetWorldGameMode() == WorldGameMode::Creative;
  page.BagPanel->SetVisible(bagVisible);
  page.Search->SetVisible(bagVisible);
  page.SortButton->SetVisible(bagVisible);
  page.RecoveryButton->SetVisible(bagVisible);
  page.DropButton->SetVisible(bagVisible);
  page.DeleteButton->SetVisible(deleteVisible);
  page.InventoryHint->SetVisible(bagVisible && mainW >= Scaled(650));

  const int toolbarH = line + pad;
  const int recoveryW =
      std::min(Scaled(120), std::max(Scaled(60), mainW / 4));
  const int sortW = std::min(Scaled(72), std::max(Scaled(44), mainW / 6));
  const int recoveryX = mainX + mainW - recoveryW;
  const int sortX = recoveryX - pad - sortW;
  const int searchW = std::max(24, sortX - pad - mainX);
  page.Search->SetBounds({mainX, top, searchW, toolbarH});
  page.SortButton->SetBounds({sortX, top, sortW, toolbarH});
  page.RecoveryButton->SetBounds({recoveryX, top, recoveryW, toolbarH});

  const int dropW = std::min(Scaled(104), std::max(Scaled(64), mainW / 4));
  const int delW = std::min(Scaled(150), std::max(Scaled(88), mainW / 3));
  const int dropX = mainX + mainW - dropW;
  const int delX = std::max(mainX, dropX - pad - delW);
  const int btnY = top + contentH - toolbarH;
  page.DropButton->SetBounds({dropX, btnY, dropW, toolbarH});
  page.DeleteButton->SetBounds({delX, btnY, std::max(0, dropX - pad - delX),
                                toolbarH});
  const int hintMaxW =
      std::max(0, (deleteVisible ? delX : dropX) - pad - mainX);
  const int hintH =
      page.InventoryHint->IsVisible()
          ? std::min(std::max(toolbarH, page.InventoryHint->GetPreferredHeight()),
                     std::max(toolbarH, contentH / 3))
          : 0;
  page.InventoryHint->SetBounds(
      {mainX, top + contentH - hintH, hintMaxW, hintH});

  const int gridTop = top + toolbarH + pad;
  const int bottomReserve = std::max(toolbarH, hintH) + pad;
  const int availGridH = std::max(32, contentH - (gridTop - top) - bottomReserve);
  const int maxSlotByH = std::max(8, availGridH / 4 - pad);
  const int maxSlotByW = std::max(8, (mainW - pad) / 10 - pad / 2);
  const int slot = std::min(maxSlotByW, maxSlotByH);
  const int bagH = std::min(availGridH, 4 * (slot + pad));
  page.BagPanel->SetBounds({mainX, gridTop, mainW, bagH});
  for (size_t i = 0; i < 40; ++i)
    page.BagSlots[i]->SetBounds({mainX + pad / 2 + int(i % 10) * (slot + pad / 2),
                                 gridTop + pad / 2 + int(i / 10) * (slot + pad),
                                 slot, slot});

  page.StatsScroll->SetVisible(Section == 2);
  page.StatsScroll->SetBounds({mainX, top, mainW, contentH});
  auto labelHeight = [&](UGuiLabel *label)
  {
    auto b = label->GetBounds();
    b.H = line;
    label->SetBounds(b);
  };
  labelHeight(page.VitalsHeader);
  labelHeight(page.AttrsHeader);
  for (auto *label : page.VitalLabels)
    labelHeight(label);
  for (auto *label : page.AttrLabels)
    labelHeight(label);
  page.StatsScroll->LayoutContent(pad / 2, pad);
  page.AppearancePanel->SetBounds({mainX, top, mainW, contentH});
  page.AppearancePanel->SetVisible(EditingAppearance);
  const int appTabH = std::min(tabH, std::max(20, contentH / 8));
  const int appActionH = std::min(line + pad, std::max(20, contentH / 8));
  const int appInnerX = mainX + pad;
  const int appInnerW = std::max(32, mainW - pad * 2);
  page.AppearanceTabs->SetBounds({appInnerX, top + pad, appInnerW, appTabH});
  const int appRowsTop = top + pad + appTabH + pad / 2;
  const int appActionY = top + contentH - pad - appActionH;
  const int appRowsAvailH = std::max(24, appActionY - pad / 2 - appRowsTop);
  const int appCount = static_cast<int>(page.AppearanceButtons.size());
  const int appMaxStep = std::max(1, appRowsAvailH / std::max(1, appCount));
  const int appStep = std::min(line + pad, appMaxStep);
  const int appBtnH =
      std::max(12, std::min(line + pad / 2, appStep - std::max(2, pad / 3)));
  for (size_t i = 0; i < page.AppearanceButtons.size(); ++i)
    page.AppearanceButtons[i]->SetBounds(
        {appInnerX, appRowsTop + int(i) * appStep, appInnerW, appBtnH});
  const int actionGap = std::max(4, pad / 2);
  const int actionW = std::max(20, (appInnerW - actionGap * 2) / 3);
  page.AppearanceRandomize->SetBounds({appInnerX, appActionY, actionW, appActionH});
  page.AppearanceApply->SetBounds(
      {appInnerX + actionW + actionGap, appActionY, actionW, appActionH});
  page.AppearanceCancel->SetBounds(
      {appInnerX + (actionW + actionGap) * 2, appActionY,
       std::max(20, appInnerW - (actionW + actionGap) * 2), appActionH});

  const int left = Hosted ? shared.Preview.X : c.X + pad,
            dw = dollW ? dollW : c.W / 3;
  page.EquipmentHeader->SetBounds({left + pad, top + pad, dw - pad * 2, line});
  page.EquipmentHeader->SetVisible(!EditingAppearance);
  const int eqContentTop = top + pad + line + pad;
  const int eqAvailH = std::max(60, top + contentH - eqContentTop - pad);
  const int eqSlot = std::max(
      16, std::min({Scaled(42), (dw - pad * 4) / 4,
                    (eqAvailH - pad * 3) / 5}));
  const int previewMaxH = std::max(16, eqAvailH - eqSlot * 3 - pad * 3);
  const int previewMaxW = std::max(16, dw - eqSlot * 2 - pad * 4);
  const int preview = std::min({Scaled(180), previewMaxW, previewMaxH});
  const int px = left + (dw - preview) / 2;
  const int py = eqContentTop + eqSlot + pad;
  page.PreviewViewport->SetBounds({px, py, preview, preview});
  if (EditingAppearance)
    page.PreviewViewport->SetBounds({left + pad, top + pad, dw - pad * 2,
                                     std::max(24, std::min(contentH - pad * 2, dw * 2))});
  const std::array<GuiRect, 4> armor{
      {{px + (preview - eqSlot) / 2, eqContentTop, eqSlot, eqSlot},
       {px - eqSlot - pad, py + (preview - eqSlot) / 2, eqSlot, eqSlot},
       {px + preview + pad, py + (preview - eqSlot) / 2, eqSlot, eqSlot},
       {px + (preview - eqSlot) / 2, py + preview + pad, eqSlot, eqSlot}}};
  for (size_t i = 0; i < 4; ++i)
  {
    page.ArmorSlots[i]->SetBounds(armor[i]);
    page.ArmorSlots[i]->SetVisible(!EditingAppearance);
  }
  const int toolY = py + preview + pad + eqSlot + pad;
  for (size_t i = 0; i < 2; ++i)
  {
    page.ToolSlots[i]->SetBounds(
        {left + pad + int(i) * (dw / 2), toolY, eqSlot, eqSlot});
    page.ToolSlots[i]->SetVisible(!EditingAppearance);
  }
}

bool UCharacterSheetScreen::PickArmorSlot(int x, int y, size_t &outSlot) const
{
  if (EditingAppearance || !Widgets.DollPanel->IsVisible())
    return false;
  for (size_t i = 0; i < Widgets.ArmorSlots.size(); ++i)
  {
    if (Widgets.ArmorSlots[i] &&
        PointInBounds(x, y, Widgets.ArmorSlots[i]->GetBounds()))
    {
      outSlot = i;
      return true;
    }
  }
  return false;
}

bool UCharacterSheetScreen::PickMainSlot(int x, int y) const
{
  if (EditingAppearance || !Widgets.DollPanel->IsVisible())
    return false;
  if (!Widgets.ToolSlots[0])
  {
    return false;
  }
  return PointInBounds(x, y, Widgets.ToolSlots[0]->GetBounds());
}

bool UCharacterSheetScreen::PickOffhandSlot(int x, int y) const
{
  if (EditingAppearance || !Widgets.DollPanel->IsVisible())
    return false;
  if (!Widgets.ToolSlots[1])
  {
    return false;
  }
  return PointInBounds(x, y, Widgets.ToolSlots[1]->GetBounds());
}

bool UCharacterSheetScreen::PickDoll(int x, int y) const
{
  return Widgets.PreviewViewport &&
         PointInBounds(x, y, Widgets.PreviewViewport->GetBounds());
}

void UCharacterSheetScreen::RefreshLabels() try
{
  if (!Stats || !Root)
    return;
  const auto snap = Stats->GetCharacterPageSnapshot(
      RecoveryOffset, RecoveryMode ? Widgets.BagSlots.size() : 0);
  auto draftBase = snap.humanAppearance.Key() + "|" + snap.skinId;
  if (!DraftInitialized || DraftOwnerId != snap.OwnerId ||
      DraftBase != draftBase)
    ResetAppearanceDraft(snap, std::move(draftBase));
  if (Widgets.TitleMeta)
  {
    std::ostringstream oss;
    oss << (snap.valid ? snap.displayName : "(none)");
    if (snap.valid && !snap.skinId.empty())
    {
      oss << " [" << snap.skinId << "]";
    }
    if (snap.valid)
    {
      oss << " (" << snap.typeId << ")";
    }
    Widgets.TitleMeta->SetText(oss.str());
  }
  Widgets.Sections->SetTabEnabled(4, snap.gameMode == WorldGameMode::Creative);
  if (Widgets.ModeLabel)
  {
    if (snap.gameMode == WorldGameMode::Creative)
    {
      Widgets.ModeLabel->SetText(
          Tr("Creative: instant mining (no drops); no wear; vitals frozen"));
    }
    else
    {
      char buf[128];
      std::snprintf(buf, sizeof(buf), "%s%s", Tr("Mode: Survival / "),
                    Tr(WorldDifficultyToString(snap.difficulty)));
      Widgets.ModeLabel->SetText(buf);
    }
  }
  if (snap.valid)
  {
    const auto &v = snap.vitals;
    Widgets.VitalLabels[0]->SetText(
        FormatBar(Tr("Health"), v.health, v.maxHealth));
    Widgets.VitalLabels[1]->SetText(
        FormatBar(Tr("Satiety"), v.satiety, v.maxSatiety));
    Widgets.VitalLabels[2]->SetText(
        FormatBar(Tr("Thirst"), v.thirst, v.maxThirst));
    Widgets.VitalLabels[3]->SetText(
        FormatBar(Tr("Fatigue"), v.fatigue, v.maxFatigue));
    Widgets.VitalLabels[4]->SetText(
        FormatBar(Tr("Breath"), v.breath, v.maxBreath));
    char wounds[96];
    std::snprintf(wounds, sizeof(wounds), "%s: %d / %d", Tr("Fatal wounds"),
                  v.fatalWounds, v.maxFatalWounds);
    Widgets.VitalLabels[5]->SetText(wounds);
    char armor[64];
    std::snprintf(armor, sizeof(armor), "%s: %.0f", Tr("Armor"), v.armor);
    Widgets.VitalLabels[6]->SetText(armor);
  }
  if (snap.valid)
  {
    const auto &a = snap.attributes;
    auto setAttr = [](UGuiLabel *lab, const char *name, int value)
    {
      char buf[96];
      std::snprintf(buf, sizeof(buf), "%s: %d", name, value);
      lab->SetText(buf);
    };
    setAttr(Widgets.AttrLabels[0], Tr("Strength"), a.strength);
    setAttr(Widgets.AttrLabels[1], Tr("Agility"), a.agility);
    setAttr(Widgets.AttrLabels[2], Tr("Endurance"), a.endurance);
    setAttr(Widgets.AttrLabels[3], Tr("Accuracy"), a.accuracy);
    setAttr(Widgets.AttrLabels[4], Tr("Intelligence"), a.intelligence);
    setAttr(Widgets.AttrLabels[5], Tr("Luck"), a.luck);
    setAttr(Widgets.AttrLabels[6], Tr("Perception"), a.perception);
  }

  if (Icons)
  {
    for (size_t i = 0; i < Widgets.ArmorSlots.size(); ++i)
    {
      const auto &s = snap.equippedArmor[i];
      if (Widgets.ArmorSlots[i] && !s.itemId.empty())
      {
        Widgets.ArmorSlots[i]->SetIconTexture(
            Icons->GetItemIconTexture(s.itemId));
        Widgets.ArmorSlots[i]->SetWearProgress(s.wear);
        Widgets.ArmorSlots[i]->SetBroken(s.broken);
        Widgets.ArmorSlots[i]->SetDimmed(false);
      }
      else if (Widgets.ArmorSlots[i])
      {
        Widgets.ArmorSlots[i]->SetIconTexture(0);
        Widgets.ArmorSlots[i]->SetWearProgress(0.f);
        Widgets.ArmorSlots[i]->SetBroken(false);
        Widgets.ArmorSlots[i]->SetDimmed(false);
      }
    }

    for (size_t i = 0; i < Widgets.ToolSlots.size(); ++i)
    {
      const auto &s = snap.equippedTools[i];
      if (Widgets.ToolSlots[i])
      {
        const auto &active = snap.slots[snap.activeRow * 10 + snap.activeSlot];
        Widgets.ToolSlots[i]->SetCountHint(i == 0 && !active.empty &&
                                                   !active.IsCatalogReference()
                                               ? std::to_string(active.count)
                                               : "");
      }
      if (Widgets.ToolSlots[i] && !s.itemId.empty())
      {
        GLuint tex = s.isBlock ? Icons->GetBlockIconTexture(s.itemId)
                               : Icons->GetItemIconTexture(s.itemId);
        if (Stats)
        {
          const InventoryEntryRef entry = i == 0
                                              ? Stats->GetActiveHandEntryRef()
                                              : Stats->GetOffhandEntryRef();
          if (!entry.empty)
            tex = Icons->GetEntryIcon(entry);
        }
        Widgets.ToolSlots[i]->SetIconTexture(tex);
        Widgets.ToolSlots[i]->SetWearProgress(s.wear);
        Widgets.ToolSlots[i]->SetBroken(s.broken);
        Widgets.ToolSlots[i]->SetDimmed(false);
      }
      else if (Widgets.ToolSlots[i])
      {
        Widgets.ToolSlots[i]->SetIconTexture(0);
        Widgets.ToolSlots[i]->SetWearProgress(0.f);
        Widgets.ToolSlots[i]->SetBroken(false);
        Widgets.ToolSlots[i]->SetDimmed(false);
      }
    }
    auto normalizeSearch = [](std::string_view text)
    {
      std::string out = Utf8::ToLower(text);
      std::replace(out.begin(), out.end(), '_', ' ');
      return out;
    };
    const std::string queryNorm =
        Widgets.Search ? normalizeSearch(Widgets.Search->GetText())
                       : std::string{};
    for (size_t i = 0; i < Widgets.BagSlots.size(); ++i)
    {
      const InventoryEntryRef empty;
      const auto &entry =
          RecoveryMode ? (i < snap.recovery.size() ? snap.recovery[i] : empty)
                       : snap.slots[i];
      auto *slot = Widgets.BagSlots[i];
      const auto tex = Icons->GetEntryIcon(entry);
      if (RecoveryMode)
        slot->SetLabel(entry.Id);
      else
        slot->SetLabel("");
      slot->SetIconTexture(tex);
      slot->SetWearProgress(entry.wear);
      slot->SetBroken(entry.broken);
      slot->SetCornerHint(!entry.empty && entry.pinned ? "*" : "");
      slot->SetCountHint(entry.empty || entry.IsCatalogReference()
                             ? ""
                             : std::to_string(entry.count));
      bool matchesQuery = queryNorm.empty();
      if (!matchesQuery && !entry.empty)
      {
        matchesQuery =
            normalizeSearch(entry.Id).find(queryNorm) != std::string::npos;
        if (!matchesQuery && Stats)
        {
          const CharacterHoverInfo info = Stats->QueryCharacterHoverInfo(entry);
          if (info.Definition && !info.Definition->DisplayName.empty())
          {
            matchesQuery =
                normalizeSearch(info.Definition->DisplayName).find(queryNorm) !=
                std::string::npos;
          }
        }
      }
      slot->SetDimmed(!matchesQuery);
      slot->SetSelected(!RecoveryMode && i / 10 == snap.activeRow &&
                        i % 10 == snap.activeSlot);
      slot->SetVisible(true);
    }
  }
  if (Widgets.RecoveryButton)
  {
    Widgets.RecoveryButton->SetLabel(
        RecoveryMode
            ? std::string(Tr("Back to bag"))
            : std::string(Tr("Recover")) + " (" +
                  std::to_string(snap.recoveryCount) + ")");
    Widgets.RecoveryButton->SetEnabled(RecoveryMode || snap.recoveryCount != 0);
    Widgets.SortButton->SetLabel(RecoveryMode ? Tr("Next") : Tr("Sort"));
    Widgets.DropButton->SetEnabled(!RecoveryMode);
    Widgets.InventoryHint->SetText(
        RecoveryMode
            ? Tr("Recovery: click to withdraw.\nUnknown definitions stay safe "
                 "until restored.")
            : Tr("Click: move | Right: split/place 1 | Shift: quick | Ctrl: "
                 "pin"));
  }
  RefreshStatusRows(snap);
  Relayout();
  RefreshTooltip(snap);
  RefreshAppearanceControls(snap.typeId == "human");
  RenderCharacterPreview(snap);
}
catch (const std::bad_alloc &)
{
  // The visible page can retry the refresh on the next update.
}

void UCharacterSheetScreen::RefreshStatusRows(const CharacterPageSnapshot &snap)
{
  auto &children = Widgets.StatsPanel->GetChildrenMutable();
  const size_t count = FixedStatusRows + 1 + snap.effects.size();
  std::vector<std::pair<size_t, std::unique_ptr<UGuiLabel>>> changed;
  const auto stage = [&](size_t index, std::string text)
  {
    if (index < children.size() &&
        static_cast<const UGuiLabel &>(*children[index]).GetText() == text)
      return;
    auto label =
        std::make_unique<UGuiLabel>(&Context->GetTheme(), std::move(text));
    label->UpdateLayout(Widgets.StatsPanel->GetBounds());
    changed.emplace_back(index, std::move(label));
  };
  char moveBuf[128];
  std::snprintf(moveBuf, sizeof(moveBuf), "%s: x%.2f | %s: %d%%",
                Tr("Move speed"), snap.movementMultiplier, Tr("Fleshy damage"),
                snap.fleshyProtection);
  stage(FixedStatusRows, moveBuf);
  const char *secSuffix =
      Context && Context->GetLanguage() == UiLanguage::Russian ? "с" : "s";
  for (size_t i = 0; i < snap.effects.size(); ++i)
  {
    const auto &effect = snap.effects[i];
    stage(FixedStatusRows + 1 + i,
          std::string(Tr(effect.DefId.c_str())) + " x" +
              std::to_string(effect.Stacks) + "  " +
              std::to_string(int(std::ceil(effect.RemainingSec))) + secSuffix);
  }

  if (count < children.size())
  {
    std::vector<std::unique_ptr<UGuiWidget>> smaller;
    smaller.reserve(count);
    for (size_t i = 0; i < count; ++i)
      smaller.push_back(std::move(children[i]));
    children.swap(smaller);
  }
  else
    children.reserve(count);
  for (auto &[index, row] : changed)
  {
    if (index < children.size())
      children[index] = std::move(row);
    else
      children.push_back(std::move(row));
  }
}

void UCharacterSheetScreen::RefreshTooltip(const CharacterPageSnapshot &snap)
{
  if (Widgets.Tooltip)
  {
    Widgets.Tooltip->SetVisible(false);
    InventoryEntryRef hover;
    bool found = false;
    size_t index;
    auto recoveryHover = [&]
    {
      if (!RecoveryMode)
        return false;
      for (size_t i = 0; i < Widgets.BagSlots.size(); ++i)
        if (Widgets.BagSlots[i]->GetBounds().Contains(PointerX, PointerY))
        {
          index = i;
          return true;
        }
      return false;
    };
    if (PickBackpackSlot(PointerX, PointerY, index) || recoveryHover())
    {
      hover = RecoveryMode ? (index < snap.recovery.size()
                                  ? snap.recovery[index]
                                  : InventoryEntryRef{})
                           : snap.slots[index];
      found = !hover.empty;
    }
    if (!found && Widgets.DollPanel->IsVisible() && Stats)
    {
      for (size_t i = 0; i < Widgets.ArmorSlots.size(); ++i)
        if (Widgets.ArmorSlots[i]->GetBounds().Contains(PointerX, PointerY))
        {
          hover = Stats->GetArmorEntryRef(i);
          found = !hover.empty;
        }
      if (Widgets.ToolSlots[0]->GetBounds().Contains(PointerX, PointerY))
      {
        hover = Stats->GetActiveHandEntryRef();
        found = !hover.empty;
      }
      if (Widgets.ToolSlots[1]->GetBounds().Contains(PointerX, PointerY))
      {
        hover = Stats->GetOffhandEntryRef();
        found = !hover.empty;
      }
    }
    const CharacterHoverInfo hoverInfo =
        (found && Stats) ? Stats->QueryCharacterHoverInfo(hover)
                         : CharacterHoverInfo{};
    if (found && hoverInfo.HasWorld)
    {
      const ItemDefinition *def = hoverInfo.Definition;
      const UiLanguage lang =
          Context ? Context->GetLanguage() : UiLanguage::English;
      std::string text = BuildItemTooltipText(
          def ? def->DisplayName : hover.Id, def, hover.wear, hover.broken,
          lang);
      text += "\n" + std::string(Tr("Count")) + ": " +
              (hover.IsCatalogReference() ? std::string(Tr("Unlimited"))
                                          : std::to_string(hover.count));
      if (hover.kind == InventoryEntryKind::Block ||
          hover.kind == InventoryEntryKind::Item)
        text += hoverInfo.CanThrow
                    ? std::string("\n") + Tr("R: charge and throw")
                    : std::string("\n") + Tr(hoverInfo.ThrowReason.c_str());
      if (!hover.contentsId.empty())
        text += "\n" + hover.contentsId + ": " +
                std::to_string(hover.contentsUnits);
      if (def && !def->Armor.Slots.empty())
        text += "\n" + std::string(Tr("Fits")) + ": " +
                Tr(def->Armor.Slots.front().c_str()) + " | " +
                Tr("Shift-click to equip");
      if (hoverInfo.HasArmorComparison)
      {
        text += "\n" + std::string(Tr("Damage taken")) + ": " +
                std::to_string(hoverInfo.CurrentDamagePct) + "% -> ~" +
                std::to_string(hoverInfo.ProjectedDamagePct) + "%";
      }
      GuiRect tooltipArea{0, 0, ViewportW, ViewportH};
      if (Hosted)
      {
        tooltipArea = PlayerWindowLayout::Compute(ViewportW, ViewportH, Metrics,
                                                  GetContentOffsetX(),
                                                  GetContentOffsetY())
                          .Window;
        tooltipArea.Y += Context->GetTheme().TitleBarHeight;
        tooltipArea.H -= Context->GetTheme().TitleBarHeight;
      }
      LayoutTooltipNearPointer(
          *Widgets.Tooltip, text, PointerX, PointerY, tooltipArea,
          Context->GetTheme(),
          MeasureTooltipTextWidth(text, Context->GetTheme(),
                                  &Context->GetRenderer()));
    }
  }
}

void UCharacterSheetScreen::ResetAppearanceDraft(
    const CharacterLookSnapshot &snap, std::string base)
{
  auto appearance = snap.humanAppearance;
  auto skin = snap.skinId;
  DraftAppearance = std::move(appearance);
  DraftSkin.swap(skin);
  DraftBase.swap(base);
  DraftOwnerId = snap.OwnerId;
  DraftInitialized = true;
}

void UCharacterSheetScreen::RefreshAppearanceControls(bool human)
{
  Widgets.AppearanceToggle->SetVisible(!Hosted && human);
  if (!human && EditingAppearance)
  {
    EditingAppearance = false;
    Relayout();
  }
  if (Widgets.AppearanceTabs &&
      Widgets.AppearanceTabs->GetActiveTab() != AppearanceCategory)
    Widgets.AppearanceTabs->SetActiveTab(AppearanceCategory);

  static constexpr std::array<const char *, 12> kHairLabels{
      "No hair", "Short", "Bob",    "Long",      "Ponytail", "Curly",
      "Braid",   "Mohawk", "Bun",   "Side part", "Shaggy",   "Buzz"};
  static constexpr std::array<const char *, 8> kColorLabels{
      "Black", "Chestnut", "Brown", "Blond", "Ginger", "Auburn", "Gray", "White"};

  auto hairLabel = [&]() -> std::string
  {
    for (size_t i = 0; i < HumanAppearance::Hairstyles.size(); ++i)
      if (DraftAppearance.hairstyleId == HumanAppearance::Hairstyles[i])
        return std::string(Tr("Hairstyle: ")) + Tr(kHairLabels[i]);
    return std::string(Tr("Hairstyle: ")) + DraftAppearance.hairstyleId;
  };
  auto hairColorLabel = [&]() -> std::string
  {
    for (size_t i = 0; i < HumanAppearance::Colors.size(); ++i)
      if (DraftAppearance.hairColorId == HumanAppearance::Colors[i])
        return std::string(Tr("Hair color: ")) + Tr(kColorLabels[i]);
    return std::string(Tr("Hair color: ")) + DraftAppearance.hairColorId;
  };

  auto prettyOpt = [&](const std::string &raw) -> std::string
  {
    const char *translated = Tr(raw.c_str());
    if (translated && raw != translated)
      return translated;
    std::string out = raw;
    bool cap = true;
    for (char &ch : out)
    {
      if (ch == '_')
      {
        ch = ' ';
        cap = true;
      }
      else if (cap && ch >= 'a' && ch <= 'z')
      {
        ch = static_cast<char>(ch - 'a' + 'A');
        cap = false;
      }
      else
      {
        cap = false;
      }
    }
    return out;
  };
  if (AppearanceCategory == 0)
  {
    Widgets.AppearanceButtons[0]->SetLabel(
        DraftAppearance.bodyVariant == "female" ? Tr("Body: female")
                                                : Tr("Body: male"));
    Widgets.AppearanceButtons[1]->SetLabel(
        DraftSkin == "human_guard"
            ? Tr("Outfit: guard")
            : (DraftSkin == "human_adventurer" ? Tr("Outfit: traveler")
                                               : Tr("Outfit: default")));
    Widgets.AppearanceButtons[2]->SetLabel(hairLabel());
    Widgets.AppearanceButtons[3]->SetLabel(hairColorLabel());
    char heightBuf[64];
    std::snprintf(heightBuf, sizeof(heightBuf), "%s%d%%", Tr("Height: "),
                  static_cast<int>(std::lround(DraftAppearance.heightScale * 100.f)));
    Widgets.AppearanceButtons[4]->SetLabel(heightBuf);
    const auto &ids = AllRoleAppearancePresetIds();
    const std::string &presetId = ids[AppearancePresetIndex % ids.size()];
    Widgets.AppearanceButtons[5]->SetLabel(std::string(Tr("Preset: ")) +
                                           prettyOpt(presetId));
  }
  else if (AppearanceCategory == 1)
  {
    Widgets.AppearanceButtons[0]->SetLabel(std::string(Tr("Skin: ")) +
                                           prettyOpt(DraftAppearance.skinToneId));
    Widgets.AppearanceButtons[1]->SetLabel(std::string(Tr("Eyes: ")) +
                                           prettyOpt(DraftAppearance.eyeColorId));
    Widgets.AppearanceButtons[2]->SetLabel(std::string(Tr("Face: ")) +
                                           prettyOpt(DraftAppearance.faceStyleId));
    Widgets.AppearanceButtons[3]->SetLabel(
        std::string(Tr("Beard: ")) +
        prettyOpt(DraftAppearance.bodyVariant == "female"
                      ? std::string("none")
                      : DraftAppearance.facialHairId));
    Widgets.AppearanceButtons[4]->SetLabel(hairColorLabel());
    Widgets.AppearanceButtons[5]->SetLabel(Tr("Reset look"));
  }
  else if (AppearanceCategory == 2)
  {
    Widgets.AppearanceButtons[0]->SetLabel(std::string(Tr("Top: ")) +
                                           prettyOpt(DraftAppearance.topId));
    Widgets.AppearanceButtons[1]->SetLabel(
        std::string(Tr("Top color: ")) +
        prettyOpt(DraftAppearance.topPrimaryColor));
    Widgets.AppearanceButtons[2]->SetLabel(
        std::string(Tr("Top trim: ")) +
        prettyOpt(DraftAppearance.topAccentColor));
    Widgets.AppearanceButtons[3]->SetLabel(std::string(Tr("Bottom: ")) +
                                           prettyOpt(DraftAppearance.bottomId));
    Widgets.AppearanceButtons[4]->SetLabel(
        std::string(Tr("Bottom color: ")) +
        prettyOpt(DraftAppearance.bottomColor));
    Widgets.AppearanceButtons[5]->SetLabel(Tr("Reset clothes"));
  }
  else
  {
    Widgets.AppearanceButtons[0]->SetLabel(
        std::string(Tr("Footwear: ")) + prettyOpt(DraftAppearance.footwearId));
    Widgets.AppearanceButtons[1]->SetLabel(
        std::string(Tr("Shoe color: ")) +
        prettyOpt(DraftAppearance.footwearColor));
    Widgets.AppearanceButtons[2]->SetLabel(
        std::string(Tr("Outerwear: ")) +
        prettyOpt(DraftAppearance.outerwearId));
    Widgets.AppearanceButtons[3]->SetLabel(
        std::string(Tr("Outer color: ")) +
        prettyOpt(DraftAppearance.outerwearColor));
    Widgets.AppearanceButtons[4]->SetLabel(
        std::string(Tr("Headwear: ")) +
        prettyOpt(DraftAppearance.headwearAccessoryId));
    Widgets.AppearanceButtons[5]->SetLabel(
        std::string(Tr("Backpack: ")) +
        prettyOpt(DraftAppearance.backAccessoryId));
  }
  Widgets.AppearanceRandomize->SetLabel(Tr("Randomize"));
  Widgets.AppearanceApply->SetLabel(Tr("Apply"));
  Widgets.AppearanceCancel->SetLabel(Tr("Cancel"));
}

void UCharacterSheetScreen::RenderCharacterPreview(
    const CharacterLookSnapshot &snap)
{
  if (!Widgets.PreviewViewport)
  {
    return;
  }
  if (!CreaturePreview || !snap.valid || snap.typeId.empty())
  {
    if (PreviewTexture != 0)
    {
      glDeleteTextures(1, &PreviewTexture);
      PreviewTexture = 0;
    }
    Widgets.PreviewViewport->SetPreviewTexture(0);
    return;
  }

  const GuiRect b = Widgets.PreviewViewport->GetBounds();
  const int size = std::max(64, std::min(b.W, b.H));

  std::array<WornArmorPreviewSlot, kWornArmorSlotCount> armorSlots{};
  std::string armorKey;
  std::string mainId;
  std::string offId;
  std::string wieldKey;
  ItemVisualInputs mainInputs, offInputs;
  for (size_t i = 0; i < kWornArmorSlotCount; ++i)
  {
    const auto &s = snap.equippedArmor[i];
    if (!s.itemId.empty() && !s.broken)
      armorSlots[i].ItemId = s.itemId;
    armorKey += s.itemId;
    armorKey.push_back('|');
    armorKey += s.broken ? '1' : '0';
    armorKey.push_back(';');
  }
  const auto &main = snap.equippedTools[0];
  const auto &off = snap.equippedTools[1];
  if (!main.itemId.empty() && !main.broken && !main.isBlock)
    mainId = main.itemId;
  if (!off.itemId.empty() && !off.broken && !off.isBlock)
    offId = off.itemId;
  wieldKey = mainId + "|" + offId;

  if (Stats)
  {
    int mainUnits = 0;
    bool mainWater = false;
    int offUnits = 0;
    bool offWater = false;
    if (Stats->QueryEquippedToolVisual(false, mainUnits, mainWater) &&
        Stats->QueryEquippedToolVisual(true, offUnits, offWater))
    {
      mainInputs.ContentsUnits = mainUnits;
      mainInputs.HasWater = mainWater;
      offInputs.ContentsUnits = offUnits;
      offInputs.HasWater = offWater;
      wieldKey += "|fill=" + std::to_string(mainInputs.ContentsUnits) + ":" +
                  std::to_string(mainInputs.HasWater) + ":" +
                  std::to_string(offInputs.ContentsUnits) + ":" +
                  std::to_string(offInputs.HasWater);
    }
  }
  wieldKey +=
      "|revision=" + std::to_string(UItemDefinitionStorage::ContentRevision());
  const float yaw = Widgets.PreviewViewport->GetYaw();
  const float pitch = Widgets.PreviewViewport->GetPitch();
  const auto &look = EditingAppearance ? DraftAppearance : snap.humanAppearance;
  const auto &skinId = EditingAppearance ? DraftSkin : snap.skinId;
  auto appearanceKey = look.Key();
  const bool sameCache =
      appearanceKey == LastCachedAppearance && PreviewTexture != 0 &&
      size == LastPreviewSize && snap.typeId == LastCachedTypeId &&
      skinId == LastCachedSkinId && armorKey == LastCachedArmorKey &&
      wieldKey == LastCachedWieldKey &&
      std::abs(yaw - LastPreviewYaw) < 0.01f &&
      std::abs(pitch - LastPreviewPitch) < 0.01f;
  if (sameCache)
  {
    return;
  }

  auto typeKey = snap.typeId;
  auto skinKey = skinId;
  UGlTextureOwner texture(CreaturePreview->RenderToUniqueTexture(
      typeKey, skinKey, size, yaw, pitch, 0.f, false, &armorSlots,
      mainId.empty() ? nullptr : &mainId, offId.empty() ? nullptr : &offId,
      &look, &mainInputs, &offInputs));
  if (!texture.Get())
    return;

  UGlTextureOwner retired(PreviewTexture);
  PreviewTexture = texture.Release();
  Widgets.PreviewViewport->SetPreviewTexture(PreviewTexture);
  LastPreviewYaw = yaw;
  LastPreviewPitch = pitch;
  LastPreviewSize = size;
  LastCachedTypeId.swap(typeKey);
  LastCachedSkinId.swap(skinKey);
  LastCachedAppearance.swap(appearanceKey);
  LastCachedArmorKey.swap(armorKey);
  LastCachedWieldKey.swap(wieldKey);
}

} // namespace cutum
