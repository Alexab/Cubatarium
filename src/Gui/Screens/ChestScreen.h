#pragma once

#include "Gui/Core/GuiScreenBase.h"
#include "Gui/Interfaces/IUChestViewModel.h"
#include <array>
#include <cstddef>
#include <string>

namespace cutum
{

class UGuiPanel;
class UGuiLabel;
class UGuiButton;
struct GuiTheme;

/// Decoupled chest storage overlay (MP-0 #4 viewer lock & MP-0 #6 zero World.h).
class UChestScreen : public UGuiScreenBase
{
public:
  static constexpr size_t kVisibleRows = 6;

  explicit UChestScreen(IUChestViewModel *viewModel);
  ~UChestScreen() override;

  void Build(UGuiContext &ctx) override;
  void Update(double dt) override;
  bool BlocksGameInput() const override { return Visible; }

  void SetVisible(bool visible);
  bool IsVisible() const noexcept { return Visible; }
  void SetViewModel(IUChestViewModel *viewModel);
  void ResetForWorldChange();
  void OnViewportChanged(int width, int height) override;

private:
  void RelayoutOnMetricsChange() override;
  void Relayout();
  void Refresh();
  void SetStatusText(const std::string &msg);

  IUChestViewModel *ViewModel{nullptr};
  const GuiTheme *Theme{nullptr};
  bool Visible{false};
  size_t PageOffset{0};
  double RefreshAccum{0.0};
  std::array<size_t, kVisibleRows> RowSlotIndices{};

  UGuiPanel *Panel{nullptr};
  UGuiLabel *HeaderLabel{nullptr};
  UGuiLabel *InfoLabel{nullptr};
  UGuiLabel *StatusLabel{nullptr};
  std::array<UGuiLabel *, kVisibleRows> RowLabels{};
  std::array<UGuiButton *, kVisibleRows> TakeButtons{};
  UGuiButton *PrevBtn{nullptr};
  UGuiButton *NextBtn{nullptr};
  UGuiButton *DepositBtn{nullptr};
  UGuiButton *TakeAllBtn{nullptr};
  UGuiButton *CloseBtn{nullptr};
};

} // namespace cutum
