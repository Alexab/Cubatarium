#pragma once
#include "App/Settings/UiSettings.h"
#include "Game/Physics/ThrowSettings.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Core/UiText.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiCheckbox.h"
#include "Gui/Widgets/GuiPanel.h"
#include <array>
#include <functional>
#include <memory>
#include <string>
namespace cutum
{
class UThrowSettingsForm
{
  const GuiTheme *Theme;
  UiLanguage Language{UiLanguage::English};
  ThrowSettings Settings;
  UGuiButton *Preset{nullptr};
  std::array<UGuiCheckbox *, 9> Boxes{};
  std::function<void()> OnLayoutChanged;

  const char *Tr(const char *label) const
  {
    return UiText::Translate(Language, label);
  }

  void Refresh(bool notifyLayout)
  {
    const bool showCustom = Settings.preset == ThrowPreset::Custom;
    if (Preset)
      Preset->SetLabel(std::string(Tr("Item throwing: ")) +
                       (Settings.preset == ThrowPreset::Free ? Tr("Free")
                        : Settings.preset == ThrowPreset::Restricted
                            ? Tr("Restricted")
                            : Tr("Custom")));
    for (size_t i = 0; i < Boxes.size(); ++i)
      if (Boxes[i])
      {
        Boxes[i]->SetChecked(Settings.Allows(static_cast<ThrowCategory>(i)));
        Boxes[i]->SetVisible(showCustom);
      }
    if (notifyLayout && OnLayoutChanged)
      OnLayoutChanged();
  }

public:
  UThrowSettingsForm(const GuiTheme *theme, ThrowSettings settings,
                     UiLanguage language = UiLanguage::English)
      : Theme(theme), Language(language), Settings(settings)
  {
  }
  void SetOnLayoutChanged(std::function<void()> handler)
  {
    OnLayoutChanged = std::move(handler);
  }
  ThrowSettings ReadSettings() const { return Settings; }
  void BuildInto(UGuiPanel &panel)
  {
    auto button = std::make_unique<UGuiButton>(Theme, "");
    Preset = button.get();
    Preset->SetOnClick(
        [this]
        {
          Settings.preset = static_cast<ThrowPreset>(
              (static_cast<int>(Settings.preset) + 1) % 3);
          Refresh(true);
        });
    panel.AddChild(std::move(button));
    const char *labels[] = {
        "Throw blocks",    "Throw materials", "Throw special projectiles",
        "Throw tools",     "Throw weapons",   "Throw food",
        "Throw equipment", "Throw utilities", "Throw uncategorized items"};
    for (size_t i = 0; i < Boxes.size(); ++i)
    {
      auto box = std::make_unique<UGuiCheckbox>(Theme, Tr(labels[i]));
      Boxes[i] = box.get();
      box->SetOnChanged(
          [this, i](bool value)
          {
            unsigned mask = 0;
            for (size_t n = 0; n < 9; ++n)
              if (Settings.Allows(static_cast<ThrowCategory>(n)))
                mask |= 1u << n;
            Settings.preset = ThrowPreset::Custom;
            Settings.allowed = value ? mask | (1u << i) : mask & ~(1u << i);
            Refresh(true);
          });
      panel.AddChild(std::move(box));
    }
    Refresh(false);
  }
  int RowHeight() const
  {
    return Theme ? Theme->FontSizeBody + Theme->Padding * 2 : 32;
  }
  int RowGap() const
  {
    return Theme ? std::max(6, Theme->Padding) : 8;
  }
  int MeasureHeight() const
  {
    const int rows = Settings.preset == ThrowPreset::Custom ? 10 : 1;
    return RowHeight() * rows + RowGap() * (rows - 1);
  }
  void Layout(const GuiRect &area) const
  {
    const int row = RowHeight();
    const int gap = RowGap();
    if (Preset)
      Preset->SetBounds({area.X, area.Y, area.W, row});
    if (Settings.preset != ThrowPreset::Custom)
      return;
    for (size_t i = 0; i < Boxes.size(); ++i)
      if (Boxes[i])
        Boxes[i]->SetBounds(
            {area.X, area.Y + (row + gap) * int(i + 1), area.W, row});
  }
};
} // namespace cutum
