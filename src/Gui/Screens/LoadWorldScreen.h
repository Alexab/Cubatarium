#pragma once

#include "Gui/Core/GuiScreenBase.h"

namespace cutum
{

class IUGuiMenuHost;
class UGuiWindow;
class UGuiDialogFrame;
class UGuiListView;
class UGuiLabel;
class UGuiButton;
class UGuiPanel;

class ULoadWorldScreen : public UGuiScreenBase
{
public:
  explicit ULoadWorldScreen(IUGuiMenuHost *host);

  void Build(UGuiContext &ctx) override;
  bool InspectCallbacks(const UGuiContext &ctx, const IUGuiMenuHost *expected,
                        size_t &bytes) const noexcept;
  void OnViewportChanged(int width, int height) override;

private:
  struct Selection { ULoadWorldScreen *owner; void operator()(int index) const; };
  struct Activate { ULoadWorldScreen *owner; void operator()(int index) const; };
  struct Load { ULoadWorldScreen *owner; void operator()() const { owner->OnLoad(); } };
  struct Cancel { ULoadWorldScreen *owner; void operator()() const; };
  void Relayout();
  void OnLoad();

  IUGuiMenuHost *Host{nullptr};
  UGuiWindow *Window{nullptr};
  UGuiDialogFrame *DialogFrame{nullptr};
  UGuiListView *List{nullptr};
  UGuiLabel *EmptyLabel{nullptr};
  UGuiLabel *PackSubtitle{nullptr};
  UGuiPanel *BodyPanel{nullptr};
  UGuiButton *LoadBtn{nullptr};
};

} // namespace cutum
