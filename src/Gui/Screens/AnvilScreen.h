#ifndef ANVIL_SCREEN_H
#define ANVIL_SCREEN_H

#include "Gui/Core/GuiScreenBase.h"
#include "Gui/Interfaces/IUAnvilViewModel.h"

#include <cstdint>
#include <optional>
#include <string>

namespace cutum
{

class IUGuiIconSource;
class UGuiPanel;
class UGuiLabel;
class UGuiButton;
class UGuiSlot;
struct GuiTheme;

struct AnvilScreenStorage
{
  size_t screenBytes{}, widgets{}, widgetBytes{}, childrenBytes{}, textBytes{},
      callbackBytes{}, requested{};
  bool supported{}, pending{};
};

/// Repair UI for the active hotbar item (uses item repair materials).
class UAnvilScreen : public UGuiScreenBase
{
public:
  UAnvilScreen(IUAnvilViewModel *viewModel, IUGuiIconSource *icons);
  ~UAnvilScreen() override;

  void Build(UGuiContext &ctx) override;
  void Update(double dt) override;
  bool BlocksGameInput() const override { return Visible; }

  void SetVisible(bool visible);
  void Toggle();
  void SetViewModel(IUAnvilViewModel *viewModel);
  void ResetForWorldChange();

  void OnViewportChanged(int width, int height) override;
  AnvilScreenStorage InspectOwnedStorage(const UGuiContext &context,
                                         const IUAnvilViewModel *viewModel,
                                         const IUGuiIconSource *icons) const noexcept;

private:
  friend struct AnvilStorageProbe;
  struct RepairAction;
  enum class ItemDisplay { Initial, NoWorld, NoActor, NoItem, Item };
  void RelayoutOnMetricsChange() override;
  void Refresh();
  void Relayout();
  void RequestRepair();
  void FinishRepair();

  IUAnvilViewModel *ViewModel{nullptr};
  IUGuiIconSource *Icons{nullptr};

  UGuiPanel *Panel{nullptr};
  UGuiLabel *Title{nullptr};
  UGuiLabel *ItemLabel{nullptr};
  UGuiLabel *Status{nullptr};
  UGuiSlot *ItemSlot{nullptr};
  UGuiButton *RepairBtn{nullptr};
  const GuiTheme *Theme{nullptr};
  bool Visible{false};
  std::optional<AnvilRepairTarget> PendingRepair;
  ItemDisplay Display{ItemDisplay::Initial};
  std::string DisplayedId;
  const void *DisplayedDefinitions{};
  uint64_t DisplayedRevision{};
  float DisplayedWear{};
  bool DisplayedBroken{};
};

} // namespace cutum

#endif
