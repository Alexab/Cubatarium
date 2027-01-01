#include "Gui/Screens/NpcInteractionScreen.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include <algorithm>
#include <memory>

namespace cutum
{

UNpcInteractionScreen::UNpcInteractionScreen(
    IUNpcInteractionViewModel *viewModel)
    : ViewModel(viewModel)
{
}

UNpcInteractionScreen::~UNpcInteractionScreen() = default;

void UNpcInteractionScreen::Build(UGuiContext &ctx)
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

  HeaderLabel = addLabel(Tr("NPC"), false);
  InfoLabel = addLabel("", true);
  RumorLabel = addLabel("", true);

  for (size_t i = 0; i < kVisibleOffers; ++i)
  {
    OfferLabels[i] = addLabel("", false);
    BuyButtons[i] = addButton(Tr("Buy"), [this, i]()
                              {
                                if (ViewModel)
                                {
                                  SetStatusText(ViewModel->BuyOffer(
                                      VisibleOfferIndices[i], 1));
                                  Refresh();
                                }
                              });
    SellButtons[i] = addButton(Tr("Sell"), [this, i]()
                               {
                                 if (ViewModel)
                                 {
                                   SetStatusText(ViewModel->SellOffer(
                                       VisibleOfferIndices[i], 1));
                                   Refresh();
                                 }
                               });
  }

  PrevPageBtn = addButton(Tr("Prev"), [this]()
                          {
                            if (OfferPageOffset >= kVisibleOffers)
                              OfferPageOffset -= kVisibleOffers;
                            else
                              OfferPageOffset = 0;
                            Refresh();
                          });
  NextPageBtn = addButton(Tr("Next"), [this]()
                          {
                            OfferPageOffset += kVisibleOffers;
                            Refresh();
                          });
  RepairBtn = addButton(Tr("Repair"), [this]()
                        {
                          if (ViewModel)
                          {
                            SetStatusText(ViewModel->RepairActiveItem());
                            Refresh();
                          }
                        });
  GiftBtn = addButton(Tr("Gift"), [this]()
                      {
                        if (ViewModel)
                        {
                          SetStatusText(ViewModel->GiveHeldGift());
                          Refresh();
                        }
                      });
  RecruitBtn = addButton(Tr("Recruit"), [this]()
                         {
                           if (ViewModel)
                           {
                             SetStatusText(ViewModel->RecruitCompanion());
                             Refresh();
                           }
                         });
  FollowBtn = addButton(Tr("Follow"), [this]()
                        {
                          if (ViewModel)
                          {
                            SetStatusText(ViewModel->SetCompanionOrder(
                                CompanionOrder::Follow));
                            Refresh();
                          }
                        });
  StayBtn = addButton(Tr("Stay"), [this]()
                      {
                        if (ViewModel)
                        {
                          SetStatusText(ViewModel->SetCompanionOrder(
                              CompanionOrder::Stay));
                          Refresh();
                        }
                      });
  GuardBtn = addButton(Tr("Guard"), [this]()
                       {
                         if (ViewModel)
                         {
                           SetStatusText(ViewModel->SetCompanionOrder(
                               CompanionOrder::GuardArea));
                           Refresh();
                         }
                       });
  CombatAssistBtn = addButton(Tr("Combat"), [this]()
                              {
                                if (ViewModel)
                                {
                                  SetStatusText(ViewModel->ToggleCombatAssist());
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

void UNpcInteractionScreen::SetVisible(bool visible)
{
  Visible = visible;
  if (Root)
    Root->SetVisible(visible);
  if (Visible)
  {
    OfferPageOffset = 0;
    RefreshAccum = 0.0;
    if (StatusLabel)
      StatusLabel->SetText("");
    Relayout();
    Refresh();
  }
}

void UNpcInteractionScreen::SetViewModel(IUNpcInteractionViewModel *viewModel)
{
  ViewModel = viewModel;
  ResetForWorldChange();
}

void UNpcInteractionScreen::ResetForWorldChange()
{
  OfferPageOffset = 0;
  if (StatusLabel)
    StatusLabel->SetText("");
}

void UNpcInteractionScreen::OnViewportChanged(int width, int height)
{
  UGuiScreenBase::OnViewportChanged(width, height);
  Relayout();
}

void UNpcInteractionScreen::RelayoutOnMetricsChange() { Relayout(); }

void UNpcInteractionScreen::Update(double dt)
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

void UNpcInteractionScreen::SetStatusText(const std::string &msg)
{
  if (!StatusLabel)
    return;
  if (Context && Context->GetLanguage() != UiLanguage::English)
    StatusLabel->SetText(Tr(msg.c_str()));
  else
    StatusLabel->SetText(msg);
}

void UNpcInteractionScreen::Relayout()
{
  if (!Panel || !Theme)
    return;
  const int pad = std::max(Scaled(8), Theme->Padding * 2);
  const int w =
      std::max(Scaled(360), std::min(ViewportW - Scaled(24), Scaled(660)));
  const int rowH = std::max(Scaled(28), Theme->MenuButtonHeight);
  const int lineH = std::max(Scaled(22), Theme->FontSizeBody + Theme->Padding);
  const int desiredH = pad * 6 + lineH * 4 +
                       static_cast<int>(kVisibleOffers) * (rowH + Scaled(4)) +
                       rowH * 3;
  const int h =
      std::max(Scaled(330), std::min(ViewportH - Scaled(24), desiredH));
  const int x = ContentOffsetX + (ViewportW - w) / 2;
  const int y = ContentOffsetY + (ViewportH - h) / 2;
  Panel->SetBounds({x, y, w, h});

  int cy = y + pad;
  if (HeaderLabel)
    HeaderLabel->SetBounds({x + pad, cy, w - pad * 2, lineH});
  cy += lineH + Scaled(4);
  if (InfoLabel)
    InfoLabel->SetBounds({x + pad, cy, w - pad * 2, lineH});
  cy += lineH + Scaled(4);
  if (RumorLabel)
    RumorLabel->SetBounds({x + pad, cy, w - pad * 2, lineH * 2});
  cy += lineH * 2 + pad / 2;

  const int btnW = Scaled(78);
  const int labelW = std::max(Scaled(120), w - pad * 3 - btnW * 2 - Scaled(8));
  for (size_t i = 0; i < kVisibleOffers; ++i)
  {
    if (OfferLabels[i])
      OfferLabels[i]->SetBounds({x + pad, cy, labelW, rowH});
    if (BuyButtons[i])
      BuyButtons[i]->SetBounds({x + pad + labelW + Scaled(4), cy, btnW, rowH});
    if (SellButtons[i])
      SellButtons[i]->SetBounds(
          {x + pad + labelW + btnW + Scaled(8), cy, btnW, rowH});
    cy += rowH + Scaled(4);
  }

  cy += pad / 2;
  const int pageBtnW = Scaled(86);
  const int gap = Scaled(4);
  if (PrevPageBtn)
    PrevPageBtn->SetBounds({x + pad, cy, pageBtnW, rowH});
  if (NextPageBtn)
    NextPageBtn->SetBounds({x + pad + pageBtnW + gap, cy, pageBtnW, rowH});
  if (RepairBtn)
    RepairBtn->SetBounds(
        {x + pad + (pageBtnW + gap) * 2, cy, Scaled(130), rowH});
  cy += rowH + Scaled(6);

  const int actionCount = 7;
  const int actionW =
      std::max(Scaled(48), (w - pad * 2 - gap * (actionCount - 1)) /
                               actionCount);
  UGuiButton *actions[7] = {GiftBtn,  RecruitBtn, FollowBtn,
                            StayBtn,  GuardBtn,   CombatAssistBtn,
                            CloseBtn};
  for (int i = 0; i < actionCount; ++i)
  {
    if (actions[i])
      actions[i]->SetBounds({x + pad + i * (actionW + gap), cy, actionW, rowH});
  }
  cy += rowH + Scaled(6);
  if (StatusLabel)
    StatusLabel->SetBounds({x + pad, cy, w - pad * 2, lineH});
}

void UNpcInteractionScreen::Refresh()
{
  const NpcInteractionSnapshot snap =
      ViewModel ? ViewModel->QuerySnapshot() : NpcInteractionSnapshot{};
  if (!snap.Valid)
  {
    if (ViewModel && Visible)
      ViewModel->RequestClose();
    if (HeaderLabel)
      HeaderLabel->SetText(Tr("No NPC selected"));
    if (InfoLabel)
      InfoLabel->SetText("");
    if (RumorLabel)
      RumorLabel->SetText("");
    for (size_t i = 0; i < kVisibleOffers; ++i)
    {
      if (OfferLabels[i])
        OfferLabels[i]->SetVisible(false);
      if (BuyButtons[i])
        BuyButtons[i]->SetVisible(false);
      if (SellButtons[i])
        SellButtons[i]->SetVisible(false);
    }
    return;
  }

  if (OfferPageOffset >= snap.Offers.size() && !snap.Offers.empty())
  {
    OfferPageOffset =
        ((snap.Offers.size() - 1) / kVisibleOffers) * kVisibleOffers;
  }
  else if (snap.Offers.empty())
  {
    OfferPageOffset = 0;
  }

  if (HeaderLabel)
    HeaderLabel->SetText(snap.DisplayName + " [" + Tr(snap.RoleId.c_str()) +
                         "]");
  if (InfoLabel)
  {
    InfoLabel->SetText(std::string(Tr("Faction")) + ": " + snap.FactionName +
                       " | " + Tr("Reputation") + ": " +
                       std::to_string(snap.Reputation) + " | " + Tr("Coins") +
                       ": " + std::to_string(snap.PlayerCoins));
  }
  if (RumorLabel)
    RumorLabel->SetText(snap.GreetingAndRumor);

  for (size_t i = 0; i < kVisibleOffers; ++i)
  {
    const size_t idx = OfferPageOffset + i;
    const bool hasOffer = snap.CanTrade && idx < snap.Offers.size();
    if (OfferLabels[i])
      OfferLabels[i]->SetVisible(hasOffer);
    if (BuyButtons[i])
      BuyButtons[i]->SetVisible(hasOffer);
    if (SellButtons[i])
      SellButtons[i]->SetVisible(hasOffer);
    if (!hasOffer)
      continue;
    const auto &o = snap.Offers[idx];
    VisibleOfferIndices[i] = o.Index;
    if (OfferLabels[i])
    {
      OfferLabels[i]->SetText(o.DisplayName + " (x" + std::to_string(o.Stock) +
                              ") B:" + std::to_string(o.BuyPrice) +
                              " S:" + std::to_string(o.SellPrice));
    }
    if (BuyButtons[i])
      BuyButtons[i]->SetEnabled(o.Stock > 0 && snap.PlayerCoins >= o.BuyPrice);
    if (SellButtons[i])
      SellButtons[i]->SetEnabled(o.PlayerOwned > 0);
  }

  const bool showPaging = snap.CanTrade && snap.Offers.size() > kVisibleOffers;
  if (PrevPageBtn)
  {
    PrevPageBtn->SetVisible(showPaging);
    PrevPageBtn->SetEnabled(OfferPageOffset > 0);
  }
  if (NextPageBtn)
  {
    NextPageBtn->SetVisible(showPaging);
    NextPageBtn->SetEnabled(OfferPageOffset + kVisibleOffers <
                            snap.Offers.size());
  }
  if (RepairBtn)
  {
    RepairBtn->SetVisible(snap.RoleId == "blacksmith");
    RepairBtn->SetEnabled(snap.CanRepair &&
                          snap.PlayerCoins >= snap.RepairCostCoins);
    RepairBtn->SetLabel(
        snap.CanRepair
            ? (std::string(Tr("Repair")) + " (" +
               std::to_string(snap.RepairCostCoins) + ")")
            : std::string(Tr("Repair")));
  }

  if (RecruitBtn)
  {
    RecruitBtn->SetVisible(!snap.IsPlayerCompanion);
    RecruitBtn->SetEnabled(snap.CanRecruit);
  }
  if (FollowBtn)
    FollowBtn->SetVisible(snap.IsPlayerCompanion);
  if (StayBtn)
    StayBtn->SetVisible(snap.IsPlayerCompanion);
  if (GuardBtn)
    GuardBtn->SetVisible(snap.IsPlayerCompanion);
  if (CombatAssistBtn)
  {
    CombatAssistBtn->SetVisible(snap.IsPlayerCompanion);
    CombatAssistBtn->SetLabel(std::string(Tr("Combat")) + ": " +
                              (snap.CombatAssist ? "ON" : "OFF"));
  }
}

} // namespace cutum
