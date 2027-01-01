#include "Gui/Screens/ChestScreen.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include <algorithm>
#include <memory>

namespace cutum
{

UChestScreen::UChestScreen(IUChestViewModel *viewModel) : ViewModel(viewModel)
{
}

UChestScreen::~UChestScreen() = default;

void UChestScreen::Build(UGuiContext &ctx)
{
  const auto *theme = &ctx.GetTheme();
  auto panel = std::make_unique<UGuiPanel>(theme);
  panel->SetDrawBackground(true);
  panel->SetZOrder(22);
  panel->SetVisible(Visible);

  auto addLabel = [&](const std::string &text, bool secondary) -> UGuiLabel *
  {
    auto lbl = std::make_unique<UGuiLabel>(theme, text);
    lbl->SetUseSecondaryColor(secondary);
    auto *ptr = lbl.get();
    panel->AddChild(std::move(lbl));
    return ptr;
  };
  auto addButton = [&](const std::string &text,
                       std::function<void()> onClick) -> UGuiButton *
  {
    auto btn = std::make_unique<UGuiButton>(theme, text);
    btn->SetOnClick(std::move(onClick));
    auto *ptr = btn.get();
    panel->AddChild(std::move(btn));
    return ptr;
  };

  HeaderLabel = addLabel(Tr("Chest"), false);
  InfoLabel = addLabel("", true);

  for (size_t i = 0; i < kVisibleRows; ++i)
  {
    RowLabels[i] = addLabel("", false);
    TakeButtons[i] = addButton(Tr("Take"), [this, i]()
                               {
                                 if (ViewModel)
                                 {
                                   SetStatusText(
                                       ViewModel->TakeSlot(RowSlotIndices[i]));
                                   Refresh();
                                 }
                               });
  }

  PrevBtn = addButton(Tr("Prev"), [this]()
                      {
                        if (PageOffset >= kVisibleRows)
                          PageOffset -= kVisibleRows;
                        else
                          PageOffset = 0;
                        Refresh();
                      });
  NextBtn = addButton(Tr("Next"), [this]()
                      {
                        PageOffset += kVisibleRows;
                        Refresh();
                      });
  DepositBtn = addButton(Tr("Deposit Held"), [this]()
                         {
                           if (ViewModel)
                           {
                             SetStatusText(ViewModel->DepositHeldItem());
                             Refresh();
                           }
                         });
  TakeAllBtn = addButton(Tr("Take All"), [this]()
                         {
                           if (ViewModel)
                           {
                             SetStatusText(ViewModel->TakeAll());
                             Refresh();
                           }
                         });
  CloseBtn = addButton(Tr("Close"), [this]()
                       {
                         if (ViewModel)
                           ViewModel->RequestClose();
                         else
                           SetVisible(false);
                       });

  StatusLabel = addLabel("", true);

  Theme = theme;
  Panel = panel.get();
  Root = std::move(panel);
  Relayout();
  Refresh();
}

void UChestScreen::SetVisible(bool visible)
{
  Visible = visible;
  if (Root)
    Root->SetVisible(visible);
  if (Visible)
  {
    PageOffset = 0;
    RefreshAccum = 0.0;
    if (StatusLabel)
      StatusLabel->SetText("");
    Relayout();
    Refresh();
  }
}

void UChestScreen::SetViewModel(IUChestViewModel *viewModel)
{
  ViewModel = viewModel;
  ResetForWorldChange();
}

void UChestScreen::ResetForWorldChange()
{
  PageOffset = 0;
  if (StatusLabel)
    StatusLabel->SetText("");
}

void UChestScreen::OnViewportChanged(int width, int height)
{
  UGuiScreenBase::OnViewportChanged(width, height);
  Relayout();
}

void UChestScreen::RelayoutOnMetricsChange() { Relayout(); }

void UChestScreen::Update(double dt)
{
  if (!Visible)
    return;
  RefreshAccum += dt;
  if (RefreshAccum >= 0.25)
  {
    RefreshAccum = 0.0;
    Refresh();
  }
}

void UChestScreen::SetStatusText(const std::string &msg)
{
  if (!StatusLabel)
    return;
  if (Context && Context->GetLanguage() != UiLanguage::English)
    StatusLabel->SetText(Tr(msg.c_str()));
  else
    StatusLabel->SetText(msg);
}

void UChestScreen::Relayout()
{
  if (!Panel || !Theme)
    return;
  const int pad = std::max(Scaled(8), Theme->Padding * 2);
  const int w =
      std::max(Scaled(360), std::min(ViewportW - Scaled(24), Scaled(560)));
  const int rowH = std::max(Scaled(28), Theme->MenuButtonHeight);
  const int lineH = std::max(Scaled(22), Theme->FontSizeBody + Theme->Padding);
  const int desiredH = pad * 6 + lineH * 3 +
                       static_cast<int>(kVisibleRows) * (rowH + Scaled(4)) +
                       rowH;
  const int h =
      std::max(Scaled(300), std::min(ViewportH - Scaled(24), desiredH));
  const int x = ContentOffsetX + (ViewportW - w) / 2;
  const int y = ContentOffsetY + (ViewportH - h) / 2;
  Panel->SetBounds({x, y, w, h});

  int cy = y + pad;
  if (HeaderLabel)
    HeaderLabel->SetBounds({x + pad, cy, w - pad * 2, lineH});
  cy += lineH + Scaled(4);
  if (InfoLabel)
    InfoLabel->SetBounds({x + pad, cy, w - pad * 2, lineH});
  cy += lineH + pad / 2;

  const int btnW = Scaled(86);
  const int labelW = std::max(Scaled(140), w - pad * 3 - btnW - Scaled(4));
  for (size_t i = 0; i < kVisibleRows; ++i)
  {
    if (RowLabels[i])
      RowLabels[i]->SetBounds({x + pad, cy, labelW, rowH});
    if (TakeButtons[i])
      TakeButtons[i]->SetBounds({x + pad + labelW + Scaled(4), cy, btnW, rowH});
    cy += rowH + Scaled(4);
  }

  cy += pad / 2;
  UGuiButton *actions[5] = {PrevBtn, NextBtn, DepositBtn, TakeAllBtn, CloseBtn};
  const int gap = Scaled(4);
  const int actionW = std::max(Scaled(52), (w - pad * 2 - gap * 4) / 5);
  for (int i = 0; i < 5; ++i)
  {
    if (actions[i])
      actions[i]->SetBounds({x + pad + i * (actionW + gap), cy, actionW, rowH});
  }
  cy += rowH + Scaled(6);
  if (StatusLabel)
    StatusLabel->SetBounds({x + pad, cy, w - pad * 2, lineH});
}

void UChestScreen::Refresh()
{
  const ChestScreenSnapshot snap =
      ViewModel ? ViewModel->QuerySnapshot() : ChestScreenSnapshot{};
  if (!snap.Valid)
  {
    if (ViewModel && Visible)
      ViewModel->RequestClose();
    return;
  }

  if (PageOffset >= snap.NonEmptySlots.size() && !snap.NonEmptySlots.empty())
  {
    PageOffset = ((snap.NonEmptySlots.size() - 1) / kVisibleRows) * kVisibleRows;
  }
  else if (snap.NonEmptySlots.empty())
  {
    PageOffset = 0;
  }

  if (HeaderLabel)
  {
    HeaderLabel->SetText(
        std::string(Tr("Chest")) + " (" + std::to_string(snap.ChestPos.x) + "," +
        std::to_string(snap.ChestPos.y) + "," + std::to_string(snap.ChestPos.z) +
        ")");
  }
  if (InfoLabel)
  {
    const size_t total = snap.NonEmptySlots.size();
    const size_t totalPages =
        std::max<size_t>(1, (total + kVisibleRows - 1) / kVisibleRows);
    const size_t curPage = (PageOffset / kVisibleRows) + 1;
    InfoLabel->SetText(std::to_string(total) + " stack(s) | Page " +
                       std::to_string(curPage) + "/" +
                       std::to_string(totalPages) +
                       (snap.HeldItemName.empty()
                            ? ""
                            : (" | Hand: " + snap.HeldItemName)));
  }

  for (size_t i = 0; i < kVisibleRows; ++i)
  {
    const size_t idx = PageOffset + i;
    const bool hasRow = idx < snap.NonEmptySlots.size();
    if (RowLabels[i])
      RowLabels[i]->SetVisible(hasRow);
    if (TakeButtons[i])
      TakeButtons[i]->SetVisible(hasRow);
    if (!hasRow)
      continue;
    const auto &slot = snap.NonEmptySlots[idx];
    RowSlotIndices[i] = slot.SlotIndex;
    if (RowLabels[i])
      RowLabels[i]->SetText(slot.DisplayName + " x" +
                            std::to_string(slot.Count));
  }

  if (PrevBtn)
    PrevBtn->SetEnabled(PageOffset > 0);
  if (NextBtn)
    NextBtn->SetEnabled(PageOffset + kVisibleRows < snap.NonEmptySlots.size());
  if (DepositBtn)
    DepositBtn->SetEnabled(snap.CanDepositHeld);
  if (TakeAllBtn)
    TakeAllBtn->SetEnabled(!snap.NonEmptySlots.empty());
}

} // namespace cutum
