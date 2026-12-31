#include "Gui/Screens/InGameHudScreen.h"
#include "Game/WorldGameMode.h"
#include "Gui/Interfaces/IUGuiIconSource.h"
#include "Gui/Interfaces/IUHudViewModel.h"
#include "Gui/Layout/GuiTooltipLayout.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiSlot.h"
#include "Version.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <string_view>

namespace cutum
{

namespace
{

template <class Widget, size_t N>
void AttachHudStatusGroup(UGuiPanel &root,
                          std::array<std::unique_ptr<Widget>, N> &widgets)
{
  root.ReserveChildren(root.GetChildren().size() + N);
  for (auto &widget : widgets)
    root.AddChild(std::move(widget));
}

} // namespace

UGuiSlot &UInGameHudScreen::HotbarSlot(size_t bar, size_t index) const
{
  return *(bar == 0 ? PrimarySlots[index]
                    : SecondarySlots[(bar - 1) * 10 + index]);
}

size_t UInGameHudScreen::ComputeHudSlotsSignature() const
{
  if (!Session)
  {
    return 0;
  }
  const size_t invSig = Session->GetInventorySignature();
  if (invSig == 0)
  {
    return 0;
  }
  size_t sig = invSig;
  const auto mix = [&](size_t value)
  { sig ^= value + 0x9e3779b9u + (sig << 6) + (sig >> 2); };
  mix(Session->GetBarCount());
  mix(Session->GetActiveHotbarRow());
  mix(static_cast<size_t>(Session->GetWorldGameMode()));
  for (size_t bar = 0; bar < 4; ++bar)
  {
    mix(Session->GetSelectedSlot(bar));
  }
  return sig == 0 ? 1u : sig;
}

void UInGameHudScreen::UpdateSlotData(size_t slotsSignature)
{
  if (slotsSignature != 0 && SlotsSyncedOnce &&
      slotsSignature == LastSlotSignature)
  {
    return;
  }
  for (size_t bar = 0; bar < 4; ++bar)
  {
    const auto entries = Session->GetBarSlots(bar);
    for (size_t i = 0; i < entries.size(); ++i)
    {
      auto &slot = HotbarSlot(bar, i);
      slot.SetLabel(entries[i].label);
      slot.SetCountHint(entries[i].CountLabel);
      slot.SetSelected(entries[i].selected);
    }
  }
  LastSlotSignature = slotsSignature;
  SlotsSyncedOnce = true;
  ++SlotSyncPassCount;
}

void UInGameHudScreen::SyncSlotIcons()
{
  if (!HotbarBuilt || !Session || !Icons)
    return;
  const size_t slotsSignature = ComputeHudSlotsSignature();
  if (slotsSignature != 0 && IconsSyncedOnce &&
      slotsSignature == LastIconSignature && !AnySlotMissingIcon)
  {
    return;
  }
  bool anyMissing = false;
  for (size_t bar = 0; bar < 4; ++bar)
  {
    const auto entries = Session->GetBarSlots(bar);
    for (size_t i = 0; i < entries.size(); ++i)
    {
      const auto &entry = entries[i];
      const auto texture = entry.Entry.empty
                               ? Icons->GetEntryIcon(entry.entryKind, entry.Id)
                               : Icons->GetEntryIcon(entry.Entry);
      if (texture == 0 && (!entry.Entry.empty || !entry.Id.empty()))
      {
        anyMissing = true;
      }
      auto &slot = HotbarSlot(bar, i);
      const bool item = entry.entryKind == InventoryEntryKind::Item;
      slot.SetIconTexture(texture);
      slot.SetWearProgress(item ? entry.wear : 0.f);
      slot.SetBroken(item && entry.broken);
    }
  }
  LastIconSignature = slotsSignature;
  IconsSyncedOnce = true;
  AnySlotMissingIcon = anyMissing;
  ++IconSyncPassCount;
}

void UInGameHudScreen::UpdateTooltips(size_t slotsSignature)
{
  if (!Session || !Tooltip || !Theme)
  {
    return;
  }
  const int mode = static_cast<int>(Session->GetWorldGameMode());
  if (slotsSignature != 0 && TooltipSyncedOnce &&
      slotsSignature == LastTooltipSignature &&
      PointerX == LastTooltipPointerX && PointerY == LastTooltipPointerY &&
      mode == LastTooltipGameMode)
  {
    return;
  }
  LastTooltipSignature = slotsSignature;
  LastTooltipPointerX = PointerX;
  LastTooltipPointerY = PointerY;
  LastTooltipGameMode = mode;
  TooltipSyncedOnce = true;

  const GuiRect viewport{GetContentOffsetX(), GetContentOffsetY(), ViewportW,
                         ViewportH};
  auto positionTip = [&](const std::string &text, int tipX, int tipY)
  {
    if (text.empty())
    {
      Tooltip->SetVisible(false);
      return;
    }
    const int textW = MeasureTooltipTextWidth(text, *Theme, Renderer);
    LayoutTooltipNearPointer(*Tooltip, text, tipX, tipY, viewport, *Theme,
                             textW);
  };

  if (PointerX >= 0 && PointerY >= 0 && RootPanel)
  {
    if (UGuiWidget *hit = RootPanel->HitTest(PointerX, PointerY))
    {
      if (ModeBadge && hit == ModeBadge)
      {
        const bool survival =
            Session->GetWorldGameMode() == WorldGameMode::Survival;
        positionTip(survival ? Tr("Survival - gather, craft, manage vitals")
                             : Tr("Creative - unlimited blocks, fly, no vitals"),
                    PointerX, PointerY);
        return;
      }
      for (size_t bar = 0; bar < 4; ++bar)
        for (size_t index = 0; index < 10; ++index)
        {
          if (hit != &HotbarSlot(bar, index))
            continue;
          const auto entries = Session->GetBarSlots(bar);
          if (!entries[index].label.empty())
          {
            positionTip(FormatHotbarTooltip(entries[index]), PointerX,
                        PointerY);
            return;
          }
          break;
        }
    }
  }

  for (size_t bar = 0; bar < 2; ++bar)
  {
    const auto entries = Session->GetBarSlots(bar);
    const size_t index = Session->GetSelectedSlot(bar);
    if (index < entries.size() && !entries[index].label.empty())
    {
      const auto &bounds = HotbarSlot(bar, index).GetBounds();
      positionTip(FormatHotbarTooltip(entries[index]), bounds.X + bounds.W / 2,
                  bounds.Y + bounds.H / 2);
      return;
    }
  }

  Tooltip->SetVisible(false);
}

std::string
UInGameHudScreen::FormatHotbarTooltip(const HotbarSlotView &slot) const
{
  if (slot.entryKind != InventoryEntryKind::Item || slot.Id.empty() || !Session)
  {
    return slot.label;
  }
  const ItemDefinition *def = Session->GetHudItemDefinition(slot.Id);
  return BuildItemTooltipText(slot.label, def, slot.wear, slot.broken);
}

void UInGameHudScreen::EnsureModeBadge()
{
  if (ModeBadgeBuilt || !RootPanel || !Theme)
  {
    return;
  }
  auto badge = std::make_unique<UGuiLabel>(Theme, "");
  badge->SetDrawBackground(true);
  badge->SetTextAlign(GuiTextAlign::Center);
  badge->SetVisible(true);
  auto hint = std::make_unique<UGuiLabel>(Theme, "");
  hint->SetTextAlign(GuiTextAlign::Center);
  hint->SetDrawBackground(true);
  auto *mode_badge = badge.get();
  auto *carry_hint = hint.get();
  std::array<std::unique_ptr<UGuiLabel>, 2> labels{std::move(badge),
                                                   std::move(hint)};
  AttachHudStatusGroup(*RootPanel, labels);
  ModeBadge = mode_badge;
  CarryHint = carry_hint;
  ModeBadgeBuilt = true;
}

void UInGameHudScreen::LayoutModeBadge()
{
  if (!ModeBadgeBuilt || !Theme || !ModeBadge)
  {
    return;
  }
  const int line = Theme->FontSizeBody + Theme->Padding;
  const int pad = Theme->Padding;
  const int w = std::max(Theme->FontSizeBody * 14, 160);
  const int x = GetContentOffsetX() + ViewportW - pad - w;
  const int y = pad + GetContentOffsetY();
  ModeBadge->SetBounds({x, y, w, line});
  if (CarryHint)
    CarryHint->SetBounds({GetContentOffsetX() + ViewportW / 6,
                          GetContentOffsetY() + ViewportH -
                              Theme->HotbarSlotSize -
                              std::max(Theme->HotbarMarginBottom,
                                       Theme->FontSizeBody + pad * 3) -
                              line * 2,
                          ViewportW * 2 / 3, line * 2});
}

void UInGameHudScreen::UpdateModeBadge()
{
  if (!ModeBadgeBuilt || !ModeBadge || !Session)
  {
    return;
  }
  const bool survival = Session->GetWorldGameMode() == WorldGameMode::Survival;
  if (survival)
  {
    const WorldDifficulty diff = Session->GetWorldDifficulty();
    const char *diffKey = "Normal";
    switch (diff)
    {
    case WorldDifficulty::Peaceful:
      diffKey = "Peaceful";
      break;
    case WorldDifficulty::Easy:
      diffKey = "Easy";
      break;
    case WorldDifficulty::Normal:
      diffKey = "Normal";
      break;
    case WorldDifficulty::Hard:
      diffKey = "Hard";
      break;
    case WorldDifficulty::Hardcore:
      diffKey = "Hardcore";
      break;
    }
    ModeBadge->SetText(std::string(Tr("Survival")) + " · " + Tr(diffKey));
  }
  else
  {
    ModeBadge->SetText(Tr("Creative"));
  }
  ModeBadge->SetVisible(true);
  if (CarryHint)
  {
    const HudCarryPrompt prompt = Session->QueryHudCarryPrompt();
    std::string text;
    if (prompt.CarryHandCount > 0)
    {
      text = std::to_string(prompt.CarryHandCount) +
             Tr(" hand(s) occupied | Charge ") +
             std::to_string(prompt.ThrowChargePercent) + "% | " + GrabHintKey +
             Tr(": place | Hold ") + ThrowHintKey + Tr(": throw | Esc: cancel");
    }
    else if (prompt.BowChargePercent > 0)
    {
      text = Tr("Bow charge ") + std::to_string(prompt.BowChargePercent) +
             Tr("% | Release right mouse to fire");
    }
    else if (prompt.HasTarget)
    {
      text = prompt.TargetHandsNeeded > 0
                 ? (GrabHintKey + Tr(": grab ") + prompt.TargetTypeId + " (" +
                    std::to_string(prompt.TargetHandsNeeded) + Tr(" hands)"))
                 : Tr("Target is too heavy or too large");
      switch (prompt.Offer)
      {
      case HudCarryPrompt::BondOffer::Feed:
        text = Tr("Right click: feed | ") + text;
        break;
      case HudCarryPrompt::BondOffer::TellToWait:
        text = Tr("Right click: wait here | ") + text;
        break;
      case HudCarryPrompt::BondOffer::TellToFollow:
        text = Tr("Right click: follow me | ") + text;
        break;
      default:
        break;
      }
    }
    else
    {
      text = prompt.Feedback;
    }
    CarryHint->SetText(text);
    CarryHint->SetVisible(!text.empty());
  }
}

void UInGameHudScreen::EnsureDebugInfoWidgets()
{
  if (DebugInfoBuilt || !RootPanel || !Theme)
  {
    return;
  }
  auto makeBadge = [this](bool alignRight)
  {
    auto lab = std::make_unique<UGuiLabel>(Theme, "");
    lab->SetInfoBadgeStyle(true, alignRight);
    return lab;
  };
  std::array<std::unique_ptr<UGuiLabel>, 3> labels{
      makeBadge(false), makeBadge(false), makeBadge(true)};
  labels[1]->SetText(kCubatariumVersion);
  const std::array<UGuiLabel *, 3> aliases{labels[0].get(), labels[1].get(),
                                           labels[2].get()};
  AttachHudStatusGroup(*RootPanel, labels);
  WorldNameInfo = aliases[0];
  VersionInfo = aliases[1];
  CoordsInfo = aliases[2];
  DebugInfoBuilt = true;
}

void UInGameHudScreen::LayoutDebugInfo()
{
  if (!DebugInfoBuilt || !Theme || !Session)
  {
    return;
  }
  const int line = Theme->FontSizeBody + Theme->Padding;
  const int pad = Theme->Padding;
  const int ox = GetContentOffsetX();
  const int oy = GetContentOffsetY();
  const int w = std::min(std::max(Theme->FontSizeBody * 24, 360),
                         std::max(1, ViewportW / 2 - pad));
  WorldNameInfo->SetBounds({ox + pad, oy + pad, w, line});
  VersionInfo->SetBounds({ox + pad, oy + ViewportH - pad - line, w, line});

  // Keep clear of the secondary hotbar column in the bottom-right corner.
  int right = ox + ViewportW - pad;
  if (Session->GetBarCount() > 1)
  {
    const int slotSize = Theme->HotbarSlotSize;
    right = ox + ViewportW - Theme->HotbarSecondaryMarginRight - slotSize - pad;
  }
  const int coordinateWidth = std::min(w, std::max(1, ViewportW / 3 - pad));
  CoordsInfo->SetBounds({right - coordinateWidth, oy + ViewportH - pad - line,
                         coordinateWidth, line});
}

void UInGameHudScreen::UpdateDebugInfo()
{
  if (!DebugInfoBuilt || !Session)
  {
    return;
  }
  const HudDebugSnapshot debug = Session->QueryHudDebugInfo();
  if (!debug.HasWorld)
  {
    WorldNameInfo->SetVisible(false);
    CoordsInfo->SetVisible(false);
    WorldNameCached = false;
    CoordsCached = false;
    return;
  }
  const size_t worldHash = std::hash<std::string_view>{}(debug.WorldName);
  if (!WorldNameCached || worldHash != LastWorldNameHash)
  {
    const std::string name =
        std::filesystem::u8path(debug.WorldName).filename().u8string();
    WorldNameInfo->SetText(name);
    WorldNameInfo->SetVisible(!name.empty());
    LastWorldNameHash = worldHash;
    WorldNameCached = true;
  }

  if (!debug.HasCamera)
  {
    CoordsInfo->SetVisible(false);
    CoordsCached = false;
    return;
  }
  const int cx = debug.CoordX;
  const int cy = debug.CoordY;
  const int cz = debug.CoordZ;
  if (!CoordsCached || cx != LastCoordX || cy != LastCoordY || cz != LastCoordZ)
  {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "X %d  Y %d  Z %d", cx, cy, cz);
    CoordsInfo->SetText(buf);
    CoordsInfo->SetVisible(true);
    LastCoordX = cx;
    LastCoordY = cy;
    LastCoordZ = cz;
    CoordsCached = true;
  }
}

} // namespace cutum
