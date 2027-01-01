#include "Gui/Screens/SettingsScreen.h"
#include "Gui/Layout/GuiLayout.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiCheckbox.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiSlider.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "Gui/Widgets/ResourcePackPickerForm.h"
#include <algorithm>

namespace cutum
{

namespace
{

GuiGridSpec BuildTwoColumnSpec(const GuiMetrics &metrics, int width)
{
  GuiGridSpec spec;
  spec.columns = metrics.IsNarrow(width) ? 1 : 2;
  spec.hGap = metrics.Dp(12);
  spec.vGap = metrics.Dp(8);
  spec.Padding = metrics.Dp(4);
  spec.columnWeights = {1, 1};
  return spec;
}

} // namespace

std::vector<GuiGridItem>
USettingsScreen::BuildGeneralGridItems(const GuiGridSpec &spec) const
{
  const int cols = std::max(1, spec.columns);
  const int labelH = Scaled(28);
  const int fieldH = Scaled(32);
  const int checkH = Scaled(30);
  const int sliderH = Scaled(28);
  std::vector<GuiGridItem> items;
  int row = 0;

  auto addLabeledField = [&](UGuiWidget *label, UGuiWidget *field)
  {
    if (cols > 1)
    {
      items.push_back({label, row, 0, 1, 1, labelH});
      items.push_back({field, row, 1, 1, 1, fieldH});
      ++row;
      return;
    }
    items.push_back({label, row++, 0, 1, 1, labelH});
    items.push_back({field, row++, 0, 1, 1, fieldH});
  };

  addLabeledField(LanguageLabel, LanguageButton);

  items.push_back({UiScaleLabel, row, 0, 1, 1, labelH});
  if (cols > 1)
  {
    items.push_back({UiScaleValueLabel, row, 1, 1, 1, fieldH});
    ++row;
    items.push_back({UiScaleSlider, row++, 0, 1, cols, sliderH});
  }
  else
  {
    ++row;
    items.push_back({UiScaleValueLabel, row++, 0, 1, 1, fieldH});
    items.push_back({UiScaleSlider, row++, 0, 1, 1, sliderH});
  }

  items.push_back({HotbarCountLabel, row, 0, 1, 1, labelH});
  if (cols > 1)
  {
    items.push_back({HotbarCountValueLabel, row++, 1, 1, 1, fieldH});
  }
  else
  {
    ++row;
    items.push_back({HotbarCountValueLabel, row++, 0, 1, 1, fieldH});
  }

  addLabeledField(HudPresetLabelWidget, HudPresetButton);
  addLabeledField(VitalsLayoutLabelWidget, VitalsLayoutButton);
  addLabeledField(VitalsStyleLabelWidget, VitalsStyleButton);
  addLabeledField(DefaultUserLabel, DefaultUserInput);
  addLabeledField(DefaultWorldLabel, DefaultWorldInput);
  items.push_back({ShowFpsBox, row++, 0, 1, cols, checkH});
  items.push_back({ShowPerformanceBox, row++, 0, 1, cols, checkH});
  items.push_back({CreatureNamesBox, row++, 0, 1, cols, checkH});
  items.push_back({ShowF1HintBox, row++, 0, 1, cols, checkH});
  items.push_back({ShowHudWorldMetaBox, row++, 0, 1, cols, checkH});
  items.push_back({LegacyHudBox, row++, 0, 1, cols, checkH});
  return items;
}

void USettingsScreen::LayoutHotbarCountControls(const GuiGridSpec &) const
{
  if (!HotbarCountValueLabel || !HotbarMinusButton || !HotbarPlusButton)
  {
    return;
  }
  const GuiRect cell = HotbarCountValueLabel->GetBounds();
  const int gap = Scaled(6);
  const int maxUnit = std::max(1, (cell.W - gap * 2) / 3);
  const int btnSize = std::min({Scaled(32), std::max(1, cell.H), maxUnit});
  const int valueW = std::min(Scaled(32), maxUnit);
  const int y = cell.Y + std::max(0, (cell.H - btnSize) / 2);
  const int startX = cell.X;
  HotbarMinusButton->SetBounds({startX, y, btnSize, btnSize});
  HotbarCountValueLabel->SetBounds(
      {startX + btnSize + gap, y, valueW, btnSize});
  HotbarPlusButton->SetBounds(
      {startX + btnSize + gap + valueW + gap, y, btnSize, btnSize});
}

int USettingsScreen::MeasureGeneralPageHeight(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  return UGuiLayout::GridMeasure(area, spec, BuildGeneralGridItems(spec));
}

void USettingsScreen::LayoutGeneralPage(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  UGuiLayout::GridPlace(area, spec, BuildGeneralGridItems(spec));
  LayoutHotbarCountControls(spec);
}

std::vector<GuiGridItem>
USettingsScreen::BuildGraphicsGridItems(const GuiGridSpec &spec) const
{
  const int cols = std::max(1, spec.columns);
  const int labelH = Scaled(28);
  const int fieldH = Scaled(32);
  const int checkH = Scaled(30);
  std::vector<GuiGridItem> items;
  int row = 0;

  auto addLabeledField = [&](UGuiWidget *label, UGuiWidget *field)
  {
    if (cols > 1)
    {
      items.push_back({label, row, 0, 1, 1, labelH});
      items.push_back({field, row, 1, 1, 1, fieldH});
      ++row;
      return;
    }
    items.push_back({label, row++, 0, 1, 1, labelH});
    items.push_back({field, row++, 0, 1, 1, fieldH});
  };

  addLabeledField(GraphicsQualityLabel, GraphicsQualityButton);
  addLabeledField(RenderDistLabel, RenderDistSlider);
  addLabeledField(LightingModeLabel, LightingModeButton);
  items.push_back({StreamingBox, row++, 0, 1, cols, checkH});
  if (cols > 1)
  {
    items.push_back({AsyncMeshingBox, row, 0, 1, 1, checkH});
    items.push_back({AsyncRelightBox, row++, 1, 1, 1, checkH});
  }
  else
  {
    items.push_back({AsyncMeshingBox, row++, 0, 1, 1, checkH});
    items.push_back({AsyncRelightBox, row++, 0, 1, 1, checkH});
  }
  if (AndroidGpuBox)
  {
    items.push_back({AndroidGpuBox, row++, 0, 1, cols, checkH});
  }
  return items;
}

int USettingsScreen::MeasureGraphicsPageHeight(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  return UGuiLayout::GridMeasure(area, spec, BuildGraphicsGridItems(spec));
}

void USettingsScreen::LayoutGraphicsPage(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  UGuiLayout::GridPlace(area, spec, BuildGraphicsGridItems(spec));
}

std::vector<GuiGridItem>
USettingsScreen::BuildAudioGridItems(const GuiGridSpec &spec) const
{
  const int cols = std::max(1, spec.columns);
  const int labelH = Scaled(28);
  const int fieldH = Scaled(32);
  const int checkH = Scaled(30);
  const int sliderH = Scaled(28);
  std::vector<GuiGridItem> items;
  int row = 0;
  items.push_back({AudioEnabledBox, row++, 0, 1, cols, checkH});
  for (int i = 0; i < 5; ++i)
  {
    items.push_back({AudioRowLabels[i], row, 0, 1, 1, labelH});
    if (cols > 1)
    {
      items.push_back({AudioValueLabels[i], row++, 1, 1, 1, fieldH});
    }
    else
    {
      ++row;
      items.push_back({AudioValueLabels[i], row++, 0, 1, 1, fieldH});
    }
    items.push_back({AudioSliders[i], row++, 0, 1, cols, sliderH});
  }
  return items;
}

int USettingsScreen::MeasureAudioPageHeight(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  return UGuiLayout::GridMeasure(area, spec, BuildAudioGridItems(spec));
}

void USettingsScreen::LayoutAudioPage(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  UGuiLayout::GridPlace(area, spec, BuildAudioGridItems(spec));
}

std::vector<GuiGridItem>
USettingsScreen::BuildControlsGridItems(const GuiGridSpec &spec) const
{
  const int cols = std::max(1, spec.columns);
  const int labelH = Scaled(28);
  const int fieldH = Scaled(32);
  const int checkH = Scaled(30);
  const int sliderH = Scaled(28);
  std::vector<GuiGridItem> items;
  int row = 0;

  if (cols > 1)
  {
    items.push_back({ControlSchemeLabel, row, 0, 1, 1, labelH});
    items.push_back({ControlSchemeButton, row++, 1, 1, 1, fieldH});
  }
  else
  {
    items.push_back({ControlSchemeLabel, row++, 0, 1, 1, labelH});
    items.push_back({ControlSchemeButton, row++, 0, 1, 1, fieldH});
  }

  auto addSliderRow =
      [&](UGuiWidget *label, UGuiWidget *value, UGuiWidget *slider)
  {
    items.push_back({label, row, 0, 1, 1, labelH});
    if (cols > 1)
    {
      items.push_back({value, row++, 1, 1, 1, fieldH});
    }
    else
    {
      ++row;
      items.push_back({value, row++, 0, 1, 1, fieldH});
    }
    items.push_back({slider, row++, 0, 1, cols, sliderH});
  };
  addSliderRow(SensitivityLabel, SensitivityValueLabel, SensitivitySlider);
  addSliderRow(FovLabel, FovValueLabel, FovSlider);

  auto addCheckPair = [&](UGuiWidget *left, UGuiWidget *right)
  {
    if (cols > 1)
    {
      items.push_back({left, row, 0, 1, 1, checkH});
      items.push_back({right, row++, 1, 1, 1, checkH});
      return;
    }
    items.push_back({left, row++, 0, 1, 1, checkH});
    items.push_back({right, row++, 0, 1, 1, checkH});
  };

  addCheckPair(InvertYBox, RawMouseBox);
  addCheckPair(StepUpBox, FoliageClimbBox);
  items.push_back({FallDamageBox, row++, 0, 1, cols, checkH});
  items.push_back({SneakEdgeBox, row++, 0, 1, cols, checkH});
  if (BotWorldEditsLabel && BotWorldEditsButton)
  {
    if (cols > 1)
    {
      items.push_back({BotWorldEditsLabel, row, 0, 1, 1, labelH});
      items.push_back({BotWorldEditsButton, row++, 1, 1, 1, fieldH});
    }
    else
    {
      items.push_back({BotWorldEditsLabel, row++, 0, 1, 1, labelH});
      items.push_back({BotWorldEditsButton, row++, 0, 1, 1, fieldH});
    }
  }
  items.push_back({BindingHelp, row++, 0, 1, cols, labelH});
  for (size_t i = 0; i < BindingInputs.size(); ++i)
  {
    items.push_back({BindingLabels[i], row, 0, 1, 1, labelH});
    if (cols == 1)
    {
      ++row;
    }
    items.push_back({BindingInputs[i], row++, cols - 1, 1, 1, fieldH});
  }
  return items;
}

int USettingsScreen::MeasureControlsPageHeight(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  return UGuiLayout::GridMeasure(area, spec, BuildControlsGridItems(spec));
}

void USettingsScreen::LayoutControlsPage(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  UGuiLayout::GridPlace(area, spec, BuildControlsGridItems(spec));
}

int USettingsScreen::MeasurePacksPageHeight(const GuiRect &area) const
{
  if (!PackForm)
  {
    return 0;
  }
  return PackForm->MeasureHeight(area);
}

void USettingsScreen::LayoutPacksPage(const GuiRect &area) const
{
  if (!PackForm)
  {
    return;
  }
  PackForm->Layout({area.X, area.Y, area.W, PackForm->MeasureHeight(area)});
}

} // namespace cutum
