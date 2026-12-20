#ifndef PAUSE_SCREEN_H
#define PAUSE_SCREEN_H

#include "Gui/Core/GuiScreenBase.h"

namespace cutum
{

class UGuiPanel;
class UGuiLabel;
class UGuiButton;
class UApplication;

/// In-game pause menu (Esc): Resume / Settings / Save and Quit to Menu.
/// Esc used to drop straight to the main menu.
class UPauseScreen : public UGuiScreenBase
{
public:
  explicit UPauseScreen(UApplication &application);
  void Build(UGuiContext &ctx) override;
  void OnViewportChanged(int width, int height) override;
  void OnMetricsChanged(const GuiMetrics &metrics) override;
  bool BlocksGameInput() const override { return Visible; }

  void SetVisible(bool visible);
  bool IsVisible() const { return Visible; }

private:
  template <void (UApplication::*Action)()> struct ButtonAction;
  void Relayout();

  UApplication &Application;
  UGuiPanel *Panel{nullptr};
  UGuiLabel *Title{nullptr};
  UGuiButton *ResumeBtn{nullptr};
  UGuiButton *SettingsBtn{nullptr};
  UGuiButton *QuitBtn{nullptr};
  bool Visible{false};
};

} // namespace cutum

#endif
