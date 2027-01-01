#include "Gui/Core/GuiOwnerAction.h"
#include "Gui/Widgets/WorldViewSettingsForm.h"

#include "Gui/Core/GuiTheme.h"
#include "Gui/Core/UiText.h"
#include "Gui/Widgets/GuiCheckbox.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiListView.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiTextInput.h"
#include <cstdlib>
#include <string>

namespace cutum
{

namespace
{

float ParseFloatOr(const std::string &text, float fallback)
{
  if (text.empty())
  {
    return fallback;
  }
  char *end = nullptr;
  const float value = std::strtof(text.c_str(), &end);
  if (end == text.c_str())
  {
    return fallback;
  }
  return value;
}

} // namespace

UWorldViewSettingsForm::UWorldViewSettingsForm(const GuiTheme *theme,
                                               UiLanguage language)
    : Theme(theme), Language(language)
{
}

void UWorldViewSettingsForm::SetOnLayoutChanged(std::function<void()> handler)
{
  OnLayoutChanged = std::move(handler);
}

void UWorldViewSettingsForm::SetSettings(const WorldViewSettings &settings)
{
  FormSettings = settings;
  FormSettings.Validate();
  if (!Built)
  {
    return;
  }
  if (ProjectionList)
  {
    ProjectionList->SetSelectedIndex(
        FormSettings.Projection == WorldProjectionMode::OrthographicIsometric
            ? 1
            : 0);
  }
  if (OrthoSizeInput)
  {
    OrthoSizeInput->SetText(
        std::to_string(static_cast<int>(FormSettings.OrthoSize)));
  }
  if (ShowFpWieldCheckbox)
  {
    ShowFpWieldCheckbox->SetChecked(FormSettings.ShowFpWield);
  }
  UpdateFieldVisibility();
}

WorldViewSettings UWorldViewSettingsForm::ReadSettings() const
{
  WorldViewSettings settings = FormSettings;
  if (ProjectionList)
  {
    settings.Projection = ProjectionList->GetSelectedIndex() == 1
                              ? WorldProjectionMode::OrthographicIsometric
                              : WorldProjectionMode::Perspective;
  }
  if (OrthoSizeInput)
  {
    settings.OrthoSize =
        ParseFloatOr(OrthoSizeInput->GetText(), settings.OrthoSize);
  }
  if (ShowFpWieldCheckbox)
  {
    settings.ShowFpWield = ShowFpWieldCheckbox->IsChecked();
  }
  settings.Validate();
  return settings;
}

void UWorldViewSettingsForm::UpdateFieldVisibility()
{
  const bool iso = ProjectionList && ProjectionList->GetSelectedIndex() == 1;
  if (OrthoSizeLabel)
  {
    OrthoSizeLabel->SetVisible(iso);
  }
  if (OrthoSizeInput)
  {
    OrthoSizeInput->SetVisible(iso);
  }
  if (OnLayoutChanged)
  {
    OnLayoutChanged();
  }
}

void UWorldViewSettingsForm::BuildInto(UGuiPanel &panel)
{
  if (Built || !Theme)
  {
    return;
  }

  const auto tr = [this](const char *label)
  { return UiText::Translate(Language, label); };

  auto section = std::make_unique<UGuiLabel>(Theme, tr("View / Projection"));
  SectionLabel = section.get();
  panel.AddChild(std::move(section));

  auto projCaption = std::make_unique<UGuiLabel>(
      Theme, tr("Perspective (FPS) or Isometric"));
  projCaption->SetUseSecondaryColor(true);
  ProjectionLabel = projCaption.get();
  panel.AddChild(std::move(projCaption));

  auto list = std::make_unique<UGuiListView>(Theme);
  ProjectionList = list.get();
  ProjectionList->SetItems({tr("Perspective (FPS)"), tr("Isometric")});
  ProjectionList->SetVisibleRowCount(2);
  ProjectionList->SetSelectedIndex(
      FormSettings.Projection == WorldProjectionMode::OrthographicIsometric ? 1
                                                                            : 0);
  ProjectionList->SetOnSelectionChanged(GuiOwnerAction{this, +[](UWorldViewSettingsForm *self, int) { self->UpdateFieldVisibility(); }});
  panel.AddChild(std::move(list));

  auto orthoLabel = std::make_unique<UGuiLabel>(Theme, tr("Ortho size (blocks)"));
  OrthoSizeLabel = orthoLabel.get();
  panel.AddChild(std::move(orthoLabel));

  auto orthoInput = std::make_unique<UGuiTextInput>(Theme);
  OrthoSizeInput = orthoInput.get();
  OrthoSizeInput->SetText(
      std::to_string(static_cast<int>(FormSettings.OrthoSize)));
  panel.AddChild(std::move(orthoInput));

  auto fpWield = std::make_unique<UGuiCheckbox>(
      Theme, tr("Show first-person hands / tool"));
  ShowFpWieldCheckbox = fpWield.get();
  ShowFpWieldCheckbox->SetChecked(FormSettings.ShowFpWield);
  ShowFpWieldCheckbox->SetDescription(
      "Perspective only; hidden in isometric. Clear-Z dual arms + held tool/block.");
  panel.AddChild(std::move(fpWield));

  Built = true;
  UpdateFieldVisibility();
}

int UWorldViewSettingsForm::MeasureHeight(const GuiRect &area) const
{
  (void)area;
  if (!Theme || !Built)
  {
    return 0;
  }
  const int baseLabelH = Theme->FontSizeBody + Theme->Padding;
  const int baseFieldH = Theme->FontSizeBody + Theme->Padding * 2;
  const int captionGap = std::max(4, Theme->Padding / 2);
  const int groupGap = std::max(8, Theme->Padding);

  auto widgetH = [&](const UGuiWidget *w, int fallback)
  { return w ? std::max(fallback, w->GetPreferredHeight()) : fallback; };

  int height = 0;
  auto add = [&](const UGuiWidget *w, int h, int gapAfter)
  {
    if (!w || !w->IsVisible())
    {
      return;
    }
    height += h + gapAfter;
  };

  add(SectionLabel, widgetH(SectionLabel, baseLabelH), captionGap);
  add(ProjectionLabel, widgetH(ProjectionLabel, baseLabelH), captionGap);
  add(ProjectionList, widgetH(ProjectionList, baseLabelH * 2), groupGap);
  add(OrthoSizeLabel, widgetH(OrthoSizeLabel, baseLabelH), captionGap);
  add(OrthoSizeInput, widgetH(OrthoSizeInput, baseFieldH), groupGap);
  add(ShowFpWieldCheckbox, widgetH(ShowFpWieldCheckbox, baseLabelH), 0);
  return height;
}

void UWorldViewSettingsForm::Layout(const GuiRect &area) const
{
  if (!Theme || !Built)
  {
    return;
  }
  const int baseLabelH = Theme->FontSizeBody + Theme->Padding;
  const int baseFieldH = Theme->FontSizeBody + Theme->Padding * 2;
  const int captionGap = std::max(4, Theme->Padding / 2);
  const int groupGap = std::max(8, Theme->Padding);
  int y = area.Y;
  const int x = area.X;
  const int w = area.W;

  auto widgetH = [&](const UGuiWidget *widget, int fallback)
  { return widget ? std::max(fallback, widget->GetPreferredHeight()) : fallback; };

  auto place = [&](UGuiWidget *widget, int height, int gapAfter)
  {
    if (!widget || !widget->IsVisible())
    {
      return;
    }
    widget->SetBounds({x, y, w, height});
    y += height + gapAfter;
  };

  place(SectionLabel, widgetH(SectionLabel, baseLabelH), captionGap);
  place(ProjectionLabel, widgetH(ProjectionLabel, baseLabelH), captionGap);
  place(ProjectionList, widgetH(ProjectionList, baseLabelH * 2), groupGap);
  place(OrthoSizeLabel, widgetH(OrthoSizeLabel, baseLabelH), captionGap);
  place(OrthoSizeInput, widgetH(OrthoSizeInput, baseFieldH), groupGap);
  place(ShowFpWieldCheckbox, widgetH(ShowFpWieldCheckbox, baseLabelH), 0);
}

} // namespace cutum
