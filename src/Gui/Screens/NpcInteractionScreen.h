#pragma once

#include "Gui/Core/GuiScreenBase.h"
#include "Gui/Interfaces/IUNpcInteractionViewModel.h"
#include <array>
#include <cstddef>
#include <string>

namespace cutum
{

class UGuiPanel;
class UGuiLabel;
class UGuiButton;
struct GuiTheme;

/// Decoupled social & trade dialog for scenario NPCs (MP-0 #6: zero World.h).
class UNpcInteractionScreen : public UGuiScreenBase
{
public:
  static constexpr size_t kVisibleOffers = 4;

  explicit UNpcInteractionScreen(IUNpcInteractionViewModel *viewModel);
  ~UNpcInteractionScreen() override;

  void Build(UGuiContext &ctx) override;
  void Update(double dt) override;
  bool BlocksGameInput() const override { return Visible; }

  void SetVisible(bool visible);
  bool IsVisible() const noexcept { return Visible; }
  void SetViewModel(IUNpcInteractionViewModel *viewModel);
  void ResetForWorldChange();
  void OnViewportChanged(int width, int height) override;

private:
  void RelayoutOnMetricsChange() override;
  void Relayout();
  void Refresh();
  void SetStatusText(const std::string &msg);

  IUNpcInteractionViewModel *ViewModel{nullptr};
  const GuiTheme *Theme{nullptr};
  bool Visible{false};
  size_t OfferPageOffset{0};
  double RefreshAccum{0.0};
  std::array<size_t, kVisibleOffers> VisibleOfferIndices{};

  UGuiPanel *Panel{nullptr};
  UGuiLabel *HeaderLabel{nullptr};
  UGuiLabel *InfoLabel{nullptr};
  UGuiLabel *RumorLabel{nullptr};
  UGuiLabel *StatusLabel{nullptr};

  std::array<UGuiLabel *, kVisibleOffers> OfferLabels{};
  std::array<UGuiButton *, kVisibleOffers> BuyButtons{};
  std::array<UGuiButton *, kVisibleOffers> SellButtons{};

  UGuiButton *PrevPageBtn{nullptr};
  UGuiButton *NextPageBtn{nullptr};
  UGuiButton *RepairBtn{nullptr};
  UGuiButton *GiftBtn{nullptr};
  UGuiButton *RecruitBtn{nullptr};
  UGuiButton *FollowBtn{nullptr};
  UGuiButton *StayBtn{nullptr};
  UGuiButton *GuardBtn{nullptr};
  UGuiButton *CombatAssistBtn{nullptr};
  UGuiButton *CloseBtn{nullptr};
};

} // namespace cutum
