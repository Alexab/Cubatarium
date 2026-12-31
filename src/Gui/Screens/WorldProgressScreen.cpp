#include "Gui/Screens/WorldProgressScreen.h"
#include "App/StoredApplicationActions.h"
#include "Core/Memory/CallbackStorageSource.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Layout/GuiLayout.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiProgressBar.h"
#include <algorithm>
#include <sstream>
#include <type_traits>
#include <typeinfo>

namespace cutum
{

namespace
{

constexpr int kCardWDesign = 420;
constexpr int kCardHMinDesign = 160;
constexpr int kStackSpacingDesign = 10;
constexpr int kStackPaddingDesign = 16;

const char *TitleForKind(WorldOperationKind kind)
{
  switch (kind)
  {
  case WorldOperationKind::Load:
    return "Loading world...";
  case WorldOperationKind::Create:
    return "Creating world...";
  case WorldOperationKind::Save:
    return "Saving world...";
  case WorldOperationKind::EnterGame:
    return "Starting game...";
  case WorldOperationKind::Shutdown:
    return "Shutting down...";
  }
  return "Please wait...";
}

} // namespace

void UWorldProgressScreen::Build(UGuiContext &ctx)
{
  auto backdrop = std::make_unique<UGuiPanel>(&ctx.GetTheme());
  backdrop->SetDrawBackground(true);
  backdrop->SetBounds(GuiRect{0, 0, ViewportW, ViewportH});

  auto card = std::make_unique<UGuiPanel>(&ctx.GetTheme());
  card->SetStackLayout(kStackSpacingDesign, kStackPaddingDesign);
  card->SetDrawBackground(true);

  auto title = std::make_unique<UGuiLabel>(&ctx.GetTheme(), Tr(TitleForKind(
                           WorldOperationKind::Load)));
  title->SetTextAlign(GuiTextAlign::Center);
  auto *title_label = title.get();
  card->AddChild(std::move(title));

  auto phase = std::make_unique<UGuiLabel>(&ctx.GetTheme(), "");
  phase->SetTextAlign(GuiTextAlign::Center);
  phase->SetUseSecondaryColor(true);
  auto *phase_label = phase.get();
  card->AddChild(std::move(phase));

  auto substage = std::make_unique<UGuiLabel>(&ctx.GetTheme(), " ");
  substage->SetTextAlign(GuiTextAlign::Center);
  substage->SetUseSecondaryColor(true);
  auto *substage_label = substage.get();
  card->AddChild(std::move(substage));

  auto bar = std::make_unique<UGuiProgressBar>(&ctx.GetTheme());
  bar->SetIndeterminate(true);
  bar->SetShowPercent(true);
  auto *progress_bar = bar.get();
  card->AddChild(std::move(bar));

  auto retry = std::make_unique<UGuiButton>(&ctx.GetTheme(), Tr("Retry save"));
  retry->SetVisible(false);
  auto *retry_button = retry.get();
  card->AddChild(std::move(retry));
  auto back = std::make_unique<UGuiButton>(&ctx.GetTheme(), Tr("Back to menu"));
  back->SetVisible(false);
  auto *back_button = back.get();
  card->AddChild(std::move(back));

  backdrop->AddChild(std::move(card));
  Root = std::move(backdrop);
  TitleLabel = title_label;
  PhaseLabel = phase_label;
  SubstageLabel = substage_label;
  ProgressBar = progress_bar;
  RetryButton = retry_button;
  BackButton = back_button;
  LayoutCentered();
}

WorldProgressScreenStorage UWorldProgressScreen::InspectOwnedStorage(
    const UGuiContext &context, const UApplication *application) const noexcept
{
  WorldProgressScreenStorage out;
  if (typeid(*this) != typeid(UWorldProgressScreen) || context.GetScreen() != this ||
      Context != &context || !Root || typeid(*Root) != typeid(UGuiPanel))
    return out;

  const auto &outer = static_cast<const UGuiPanel &>(*Root);
  const auto &outer_children = outer.GetChildren();
  if (outer_children.size() != 1 || !outer_children[0] ||
      typeid(*outer_children[0]) != typeid(UGuiPanel))
    return out;
  const auto &card = static_cast<const UGuiPanel &>(*outer_children[0]);
  const auto &children = card.GetChildren();
  const size_t optional_buttons = size_t(ChooseFolderButton != nullptr) + size_t(QuarantineButton != nullptr);
  if (children.size() != 6 + optional_buttons)
    return out;

  const auto *theme = &context.GetTheme();
  const auto matches = [theme](const auto &child, const auto *alias) {
    using Widget = std::remove_cv_t<std::remove_pointer_t<decltype(alias)>>;
    return child && child.get() == alias && typeid(*child) == typeid(Widget) &&
           child->GetChildren().empty() && alias->GetTheme() == theme;
  };
  out.bindings_match = outer.GetTheme() == theme && card.GetTheme() == theme &&
      matches(children[0], TitleLabel) && matches(children[1], PhaseLabel) &&
      matches(children[2], SubstageLabel) && matches(children[3], ProgressBar) &&
      matches(children[4], RetryButton) && matches(children[5], BackButton);
  // Optional buttons are appended on first use, in either order.
  for (size_t i = 6; i < children.size(); ++i)
    out.bindings_match = out.bindings_match &&
        ((ChooseFolderButton && matches(children[i], ChooseFolderButton)) ||
         (QuarantineButton && matches(children[i], QuarantineButton)));
  if (!out.bindings_match)
    return out;

  out.screen_bytes = sizeof(*this);
  out.widgets = 2 + children.size();
  out.widget_bytes = 2 * sizeof(UGuiPanel) + 3 * sizeof(UGuiLabel) +
                     sizeof(UGuiProgressBar) + (2 + optional_buttons) * sizeof(UGuiButton);
  StlSourceStorage slots, texts, total;
  const auto count_children = [&slots](const UGuiWidget &widget) {
    slots.Buffer(widget.GetChildren().capacity(), sizeof(std::unique_ptr<UGuiWidget>));
  };
  count_children(outer);
  count_children(card);
  for (const auto &child : children)
    count_children(*child);
  texts.Text(FailureMessage);
  for (const auto *label : {TitleLabel, PhaseLabel, SubstageLabel})
    texts.Text(label->GetText());
  texts.Text(ProgressBar->GetLabel());
  texts.Text(RetryButton->GetLabel());
  texts.Text(BackButton->GetLabel());
  const auto retry = InspectKnownOwnerCallback<ApplicationScheduleRetrySaveAction>(
      RetryButton->GetOnClick(), application, StlSourceStorage::SupportedProfile());
  const auto back = InspectKnownOwnerCallback<ApplicationScheduleShowMenuAction>(
      BackButton->GetOnClick(), application, StlSourceStorage::SupportedProfile());
  const auto choose = ChooseFolderButton
      ? InspectKnownOwnerCallback<ApplicationScheduleChooseSaveFolderAction>(
          ChooseFolderButton->GetOnClick(), application, StlSourceStorage::SupportedProfile())
      : decltype(back){};
  if (ChooseFolderButton)
    texts.Text(ChooseFolderButton->GetLabel());
  const auto quarantine = QuarantineButton
      ? InspectKnownOwnerCallback<ApplicationScheduleQuarantineTerrainAction>(
          QuarantineButton->GetOnClick(), application, StlSourceStorage::SupportedProfile())
      : decltype(back){};
  if (QuarantineButton)
    texts.Text(QuarantineButton->GetLabel());
  const bool choose_supported = !ChooseFolderButton || choose.supported;
  const bool quarantine_supported = !QuarantineButton || quarantine.supported;
  out.callback_present = {retry.present, back.present, choose.present, quarantine.present};
  out.callback_supported = {retry.supported, back.supported, choose_supported, quarantine_supported};
  out.callback_bytes = retry.requests + back.requests + choose.requests + quarantine.requests;
  out.children_bytes = slots.bytes.requested;
  out.text_bytes = texts.bytes.requested;
  for (const auto amount : {out.screen_bytes, out.widget_bytes, out.children_bytes,
                            out.text_bytes, out.callback_bytes})
    total.Add(amount);
  out.requested = total.bytes.requested;
  out.supported = slots.bytes.supported && texts.bytes.supported && total.bytes.supported &&
                  retry.supported && back.supported && choose_supported && quarantine_supported;
  return out;
}

void UWorldProgressScreen::OnViewportChanged(int width, int height)
{
  UGuiScreenBase::OnViewportChanged(width, height);
  LayoutCentered();
}

void UWorldProgressScreen::LayoutCentered()
{
  if (!Root || Root->GetChildren().empty())
  {
    return;
  }
  Root->SetBounds(GuiRect{0, 0, ViewportW, ViewportH});
  UGuiWidget *card = Root->GetChildren().front().get();
  const int cardW = std::min(Scaled(kCardWDesign), std::max(1, ViewportW));
  if (!FailureMessage.empty() && Context && PhaseLabel)
  {
    const int width = std::max(1, cardW - 2 * Scaled(kStackPaddingDesign) -
                                      2 * Context->GetTheme().Padding);
    std::istringstream words(FailureMessage);
    std::string word, line, wrapped;
    while (words >> word)
    {
      const auto candidate = line.empty() ? word : line + " " + word;
      if (!line.empty() &&
          Context->GetRenderer().MeasureTextWidth(candidate) > width)
      {
        wrapped += line + '\n';
        line = word;
      }
      else
        line = candidate;
    }
    PhaseLabel->SetText(wrapped + line);
  }

  std::vector<UGuiWidget *> stackChildren;
  stackChildren.reserve(card->GetChildren().size());
  for (const auto &child : card->GetChildren())
  {
    if (child->IsVisible())
    {
      stackChildren.push_back(child.get());
    }
  }

  const int spacing = Scaled(kStackSpacingDesign);
  const int padding = Scaled(kStackPaddingDesign);
  const int contentH = UGuiLayout::StackVerticalMeasure(
      {0, 0, cardW, 100000}, spacing, padding, stackChildren);
  const int cardH =
      std::min(std::max(Scaled(kCardHMinDesign), contentH), std::max(1, ViewportH));
  const int x = std::max(0, (ViewportW - cardW) / 2);
  const int y = std::max(0, (ViewportH - cardH) / 2);
  card->SetBounds(GuiRect{x, y, cardW, cardH});
  UGuiLayout::StackVertical(card->GetBounds(), spacing, padding, stackChildren);
}

void UWorldProgressScreen::ApplySnapshot(const ProgressSnapshot &snapshot)
{
  const bool failed = !snapshot.active && !snapshot.succeeded;
  const bool load_failed = failed && snapshot.kind == WorldOperationKind::Load;
  FailureMessage = failed ? snapshot.errorMessage : std::string{};
  if (TitleLabel)
  {
    TitleLabel->SetText(load_failed ? Tr("World could not be opened")
                         : failed ? Tr("Save failed") : Tr(TitleForKind(snapshot.kind)));
  }
  if (PhaseLabel)
  {
    PhaseLabel->SetText(snapshot.message.empty() ? " " : snapshot.message);
  }
  if (SubstageLabel)
  {
    // Structured counters from the snapshot - no message-string parsing.
    SubstageLabel->SetText(load_failed ? " " : failed ? Tr("Your changes are still in memory.")
                           : snapshot.subTotal > 0
                               ? std::to_string(std::max(0, snapshot.subDone)) +
                                     "/" + std::to_string(snapshot.subTotal)
                               : std::string(" "));
  }
  if (ProgressBar)
  {
    ProgressBar->SetVisible(!failed);
    if (snapshot.fraction < 0.f)
    {
      ProgressBar->SetIndeterminate(true);
    }
    else
    {
      ProgressBar->SetValue(snapshot.fraction);
    }
  }
  LayoutCentered();
}

void UWorldProgressScreen::SetFailureActions(std::function<void()> retry,
                                             std::function<void()> back,
                                             std::function<void()> choose_folder,
                                             std::function<void()> quarantine_terrain)
{
  if (RetryButton)
  {
    RetryButton->SetVisible(bool(retry));
    RetryButton->SetOnClick(std::move(retry));
  }
  if (BackButton)
  {
    BackButton->SetOnClick(std::move(back));
    BackButton->SetVisible(true);
  }
  if (choose_folder && !ChooseFolderButton)
  {
    auto button = std::make_unique<UGuiButton>(&Context->GetTheme(), Tr("Choose save folder"));
    auto *alias = button.get();
    Root->GetChildren().front()->AddChild(std::move(button));
    ChooseFolderButton = alias;
  }
  if (ChooseFolderButton)
  {
    ChooseFolderButton->SetVisible(bool(choose_folder));
    ChooseFolderButton->SetOnClick(std::move(choose_folder));
  }
  if (quarantine_terrain && !QuarantineButton)
  {
    auto button = std::make_unique<UGuiButton>(&Context->GetTheme(),
                                               Tr("Quarantine damaged area and save"));
    auto *alias = button.get();
    Root->GetChildren().front()->AddChild(std::move(button));
    QuarantineButton = alias;
  }
  if (QuarantineButton)
  {
    QuarantineButton->SetVisible(bool(quarantine_terrain));
    QuarantineButton->SetOnClick(std::move(quarantine_terrain));
  }
  LayoutCentered();
}

} // namespace cutum
