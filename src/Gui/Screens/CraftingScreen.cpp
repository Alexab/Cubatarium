#include "Gui/Screens/CraftingScreen.h"
#include "Core/Utf8Util.h"
#include "Audio/AudioApi.h"
#include "Core/Memory/CallbackStorageSource.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Interfaces/IUCraftingViewModel.h"
#include "Gui/Interfaces/IUGuiIconSource.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiCheckbox.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiProgressBar.h"
#include "Gui/Widgets/GuiScrollView.h"
#include "Gui/Widgets/GuiSlot.h"
#include "Gui/Widgets/GuiTabBar.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "ResourcePacks/BlockNameUtil.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iterator>
#include <memory>
#include <new>
#include <sstream>
#include <typeinfo>

namespace cutum
{

namespace
{
constexpr const char *CategoriesText[]{"All", "Tools", "Armor", "Utility",
                                        "Food", "Materials", "Stations"};
}

class UCraftingScreen::RecipeRow final : public UGuiPanel
{
public:
  RecipeRow(const GuiTheme *theme, const RecipeDefinition &recipe, int height,
            int slotSize, int buttonWidth, int buttonHeight, int pad)
      : UGuiPanel(theme), Recipe(recipe), Height(height), SlotSize(slotSize),
        ButtonWidth(buttonWidth), ButtonHeight(buttonHeight), Pad(pad)
  {
    SetDrawBackground(false);
    ReserveChildren(3);
  }

  int GetPreferredHeight() const override { return Height; }

  void SetBounds(const GuiRect &bounds) override
  {
    UGuiPanel::SetBounds(bounds);
    const int iconY = bounds.Y + std::max(2, (Height - SlotSize) / 2);
    Icon->SetBounds({bounds.X + Pad / 2, iconY, SlotSize, SlotSize});
    const int btnY = bounds.Y + std::max(2, (Height - ButtonHeight) / 2);
    Button->SetBounds({bounds.X + bounds.W - ButtonWidth - Pad, btnY,
                       ButtonWidth, ButtonHeight});
    Text->SetBounds(
        {bounds.X + SlotSize + Pad + Pad / 2, bounds.Y + Pad / 2,
         std::max(0, bounds.W - SlotSize - ButtonWidth - Pad * 3),
         std::max(0, Height - Pad)});
  }

  const RecipeDefinition &Recipe;
  UGuiSlot *Icon{};
  UGuiLabel *Text{};
  UGuiButton *Button{};
  bool ItemIcon{};

private:
  int Height, SlotSize, ButtonWidth, ButtonHeight, Pad;
};

struct UCraftingScreen::RecipeAction
{
  UCraftingScreen *owner;
  const RecipeDefinition *Recipe;
  void operator()() const { owner->StartRecipe(*Recipe); }
};

UCraftingScreen::UCraftingScreen(IUCraftingViewModel *viewModel,
                                 IUGuiIconSource *icons)
    : ViewModel(viewModel), Icons(icons)
{
}

UCraftingScreen::~UCraftingScreen() = default;

bool UCraftingScreen::IsSearchFocused() const
{
  return Search && Search->IsFocused();
}
bool UCraftingScreen::RouteTextKey(const GuiKeyEvent &e)
{
  return IsSearchFocused() ? Search->OnKey(e) : false;
}
bool UCraftingScreen::RouteTextChar(const GuiCharEvent &e)
{
  return IsSearchFocused() ? Search->OnChar(e) : false;
}
std::string UCraftingScreen::FormatItemName(const std::string &id) const
{
  if (ViewModel)
  {
    std::string display = ViewModel->GetDisplayName(id);
    if (!display.empty())
      return display;
  }
  return HumanizeBlockName(id);
}

std::string UCraftingScreen::FormatBatchLabel() const
{
  if (Batch == 0)
    return std::string(Tr("Count: ")) + Tr("Max");
  return std::string(Tr("Count: ")) + std::to_string(Batch);
}

int UCraftingScreen::ResolveBatchCount(const RecipeDefinition &recipe) const
{
  if (Batch > 0)
    return Batch;
  if (!ViewModel || !ViewModel->HasControlledActor())
    return 1;
  return std::max(1, ViewModel->GetMaxCraftableBatch(Recipes, recipe));
}

std::string UCraftingScreen::LocalizeReason(const std::string &reason) const
{
  static constexpr std::string_view kReqPrefix = "Requires nearby ";
  static constexpr std::string_view kMissPrefix = "Missing ";
  if (reason.rfind(kReqPrefix.data(), 0) == 0)
  {
    const std::string station = reason.substr(kReqPrefix.size());
    return std::string(Tr("Requires nearby ")) + Tr(station.c_str());
  }
  if (reason.rfind(kMissPrefix.data(), 0) == 0)
  {
    const std::string item = reason.substr(kMissPrefix.size());
    return std::string(Tr("Missing ")) + FormatItemName(item);
  }
  return Tr(reason.c_str());
}

void UCraftingScreen::CancelPendingCraft()
{
  if (!PendingRecipe)
    return;
  PendingRecipe = nullptr;
  CraftRemaining = 0.f;
  CraftTotal = 0.f;
  StatusText.clear();
  if (Status)
    Status->ClearText();
  if (CraftProgressBar)
    CraftProgressBar->SetVisible(false);
  if (CancelCraftBtn)
    CancelCraftBtn->SetVisible(false);
}

void UCraftingScreen::Build(UGuiContext &ctx)
{
  const auto &theme = ctx.GetTheme();
  auto panel = std::make_unique<UGuiPanel>(&theme);
  panel->SetDrawBackground(true);
  panel->SetZOrder(20);
  panel->SetVisible(Visible);
  panel->ReserveChildren(9);

  auto title = std::make_unique<UGuiLabel>(&theme, Tr("Crafting"));
  auto *nextTitle = title.get();
  panel->AddChild(std::move(title));

  auto search = std::make_unique<UGuiTextInput>(&theme);
  auto *nextSearch = search.get();
  search->SetClipboard(ctx.GetClipboard());
  search->SetPlaceholder(Tr("Search..."));
  if (Search)
    search->SetText(Search->GetText());
  search->SetOnEdited([this] { RowsDirty = true; RefreshList(); });
  panel->AddChild(std::move(search));

  auto craftableOnly = std::make_unique<UGuiCheckbox>(&theme, Tr("Craftable only"));
  auto *nextCraftableOnly = craftableOnly.get();
  craftableOnly->SetChecked(CraftableOnly);
  craftableOnly->SetOnChanged([this](bool checked)
  {
    CraftableOnly = checked;
    RowsDirty = true;
    RefreshList();
  });
  panel->AddChild(std::move(craftableOnly));

  auto tabs = std::make_unique<UGuiTabBar>(&theme);
  auto *nextCategories = tabs.get();
  std::vector<std::string> tabLabels;
  tabLabels.reserve(std::size(CategoriesText));
  for (const char *cat : CategoriesText)
    tabLabels.emplace_back(Tr(cat));
  tabs->SetTabs(std::move(tabLabels));
  tabs->SetActiveTab(Category);
  tabs->SetOnTabChanged([this](int i)
  {
    Category = i;
    RowsDirty = true;
    RefreshList();
  });
  panel->AddChild(std::move(tabs));

  auto batch = std::make_unique<UGuiButton>(&theme, FormatBatchLabel());
  auto *nextBatch = batch.get();
  batch->SetOnClick([this]
  {
    if (PendingRecipe)
      return;
    const int next = Batch == 1 ? 5 : (Batch == 5 ? 0 : 1);
    Batch = next;
    BatchButton->SetLabel(FormatBatchLabel());
    RowsDirty = true;
    RefreshList();
  });
  panel->AddChild(std::move(batch));

  auto status = std::make_unique<UGuiLabel>(&theme, StatusText);
  auto *nextStatus = status.get();
  status->SetUseSecondaryColor(true);
  panel->AddChild(std::move(status));

  auto progress = std::make_unique<UGuiProgressBar>(&theme);
  auto *nextProgress = progress.get();
  progress->SetShowPercent(false);
  progress->SetVisible(PendingRecipe != nullptr && CraftTotal > 0.001f);
  panel->AddChild(std::move(progress));

  auto cancelBtn = std::make_unique<UGuiButton>(&theme, Tr("Cancel craft"));
  auto *nextCancel = cancelBtn.get();
  cancelBtn->SetVisible(PendingRecipe != nullptr && CraftTotal > 0.001f);
  cancelBtn->SetOnClick([this] { CancelPendingCraft(); });
  panel->AddChild(std::move(cancelBtn));

  auto *nextScroll = Scroll;
  if (Root)
    panel->GetChildrenMutable().push_back(
        std::move(Panel->GetChildrenMutable().back()));
  else
  {
    auto scroll = std::make_unique<UGuiScrollView>(&theme);
    nextScroll = scroll.get();
    panel->AddChild(std::move(scroll));
  }

  Theme = &theme;
  Panel = panel.get();
  Title = nextTitle;
  Search = nextSearch;
  CraftableOnlyBox = nextCraftableOnly;
  Categories = nextCategories;
  BatchButton = nextBatch;
  Status = nextStatus;
  CraftProgressBar = nextProgress;
  CancelCraftBtn = nextCancel;
  Scroll = nextScroll;
  Root = std::move(panel);
  Relayout();
}

void UCraftingScreen::OnViewportChanged(int width, int height)
{
  UGuiScreenBase::OnViewportChanged(width, height);
  Relayout();
}

void UCraftingScreen::RelayoutOnMetricsChange()
{
  Relayout();
}

void UCraftingScreen::ResetForWorldChange()
{
  if (PendingRecipe)
    StatusText.clear();
  PendingRecipe = nullptr;
  PendingBatch = 1;
  CraftRemaining = 0;
  CraftTotal = 0;
  if (CraftProgressBar)
    CraftProgressBar->SetVisible(false);
  if (CancelCraftBtn)
    CancelCraftBtn->SetVisible(false);
  RowsDirty = true;
}

void UCraftingScreen::SetViewModel(IUCraftingViewModel *viewModel)
{
  if (ViewModel != viewModel)
  {
    ViewModel = viewModel;
    ResetForWorldChange();
  }
}

void UCraftingScreen::SetVisible(bool visible)
{
  if (!visible)
  {
    if (PendingRecipe)
      StatusText.clear();
    PendingRecipe = nullptr;
    PendingBatch = 1;
    CraftRemaining = 0;
    CraftTotal = 0;
    PointerPressed = false;
    if (Search)
      Search->SetFocused(false);
    if (CraftProgressBar)
      CraftProgressBar->SetVisible(false);
    if (CancelCraftBtn)
      CancelCraftBtn->SetVisible(false);
  }
  if (visible && !Visible)
    RowsDirty = true;
  Visible = visible;
  if (Root)
    Root->SetVisible(visible);
  if (visible)
  {
    Relayout();
    RefreshList();
  }
}

void UCraftingScreen::Toggle() { SetVisible(!Visible); }

void UCraftingScreen::Update(double dt) try
{
  if (PendingRecipe)
  {
    const bool sameActor = ViewModel && ViewModel->HasControlledActor() &&
                           ViewModel->GetControlledActorId() == CraftOwner;
    if (!sameActor)
    {
      CancelPendingCraft();
    }
    else
    {
      CraftRemaining = std::max(0.f, CraftRemaining - float(dt));
      if (CraftRemaining <= 0)
      {
        const auto &recipe = *PendingRecipe;
        const int count = std::max(1, PendingBatch);
        auto crafted = std::string(Tr("Crafted")) + " " +
            std::to_string(static_cast<long long>(recipe.Output.Count) * count) +
            " x " + FormatItemName(recipe.Output.Id);
        std::string reason;
        const bool ok =
            ViewModel->TryCraftBatch(Recipes, recipe, count, &reason);
        if (ok)
        {
          UAudioEvent done;
          done.Kind = AudioEventKind::Craft;
          UAudioApi::Post(done);
        }
        else
        {
          reason = LocalizeReason(reason);
        }
        StatusText.swap(ok ? crafted : reason);
        PendingRecipe = nullptr;
        CraftTotal = 0.f;
        RowsDirty = true;
      }
      else
      {
        StatusText = std::string(Tr("Processing: ")) +
            std::to_string(int(std::ceil(CraftRemaining))) +
            Tr(" s (close to cancel)");
      }
    }
  }

  const bool showProgress = PendingRecipe != nullptr && CraftTotal > 0.001f;
  if (CraftProgressBar)
  {
    CraftProgressBar->SetVisible(showProgress);
    if (showProgress)
    {
      const float frac =
          std::clamp(1.f - CraftRemaining / CraftTotal, 0.f, 1.f);
      CraftProgressBar->SetValue(frac);
    }
  }
  if (CancelCraftBtn)
  {
    CancelCraftBtn->SetVisible(showProgress);
  }

  RefreshList();
  if (Status && Status->GetText() != StatusText)
    Status->SetText(StatusText);
  if (Visible && Icons)
  {
    if (Icons->PendingItemIcons() > 0)
      Icons->WarmupItemIcons(4);
    RefreshRecipeIcons();
  }
}
catch (const std::bad_alloc &)
{
  // A refused inventory transaction stays pending, and published rows remain valid.
}

void UCraftingScreen::RefreshList() try
{
  if (!RowsDirty || !Visible || PointerPressed || !Scroll)
    return;
  if (!RecipesLoaded)
  {
    Recipes.LoadFromDirectory("content/recipes");
    RecipesLoaded = true;
  }
  RebuildList();
  RowsDirty = false;
}
catch (const std::bad_alloc &)
{
  // Keep the current row tree and retry on the next visible update.
}

void UCraftingScreen::StartRecipe(const RecipeDefinition &recipe) try
{
  if (!Visible)
    return;
  if (!ViewModel || !ViewModel->HasActiveWorld())
  {
    StatusText = Tr("No world");
    return;
  }
  if (!ViewModel->HasControlledActor())
  {
    StatusText = Tr("No controlled creature");
    return;
  }
  if (PendingRecipe)
  {
    StatusText = Tr("A recipe is already processing");
    return;
  }
  const int count = ResolveBatchCount(recipe);
  std::string reason;
  if (!ViewModel->CanCraftBatch(Recipes, recipe, count, &reason))
  {
    StatusText = LocalizeReason(reason);
    return;
  }
  StatusText = std::string(Tr("Processing")) + " " + FormatItemName(recipe.Output.Id);
  CraftOwner = ViewModel->GetControlledActorId();
  PendingBatch = count;
  CraftRemaining =
      ViewModel->IsControlledActorCreative() ? 0.f : recipe.Seconds * count;
  CraftTotal = CraftRemaining;
  PendingRecipe = &recipe;
}
catch (const std::bad_alloc &)
{
  // No queued recipe has been published.
}

void UCraftingScreen::Relayout()
{
  if (!Panel || !Theme)
  {
    return;
  }
  const int pad = std::max(Scaled(8), Theme->Padding);
  const int outerMargin = Scaled(16);
  const int w = std::max(Scaled(320), std::min(ViewportW - outerMargin, Scaled(960)));
  const int h = std::max(Scaled(260), std::min(ViewportH - outerMargin, Scaled(660)));
  const int x = ContentOffsetX + (ViewportW - w) / 2;
  const int y = ContentOffsetY + (ViewportH - h) / 2;
  Panel->SetBounds({x, y, w, h});

  const int titleH = std::max(Scaled(26), Theme->TitleBarHeight + pad / 2);
  const int controlH = std::max(Scaled(30), Theme->FontSizeBody + pad * 2);
  const int tabH = std::max(Scaled(28), Theme->TabBarHeight);
  const int statusH = std::max(Scaled(24), Theme->FontSizeBody + pad);

  int curY = y + pad;
  if (Title)
  {
    Title->SetBounds({x + pad, curY, w - pad * 2, titleH});
  }
  curY += titleH + pad / 2;

  const int innerW = std::max(1, w - pad * 2);
  const int toolbarAvail = std::max(1, innerW - pad * 2);
  const int batchW = std::min(Scaled(140), std::max(1, toolbarAvail / 4));
  const int filterW = std::min(Scaled(180), std::max(1, toolbarAvail / 3));
  const int searchW = std::max(1, toolbarAvail - batchW - filterW);
  if (Search)
  {
    Search->SetBounds({x + pad, curY, searchW, controlH});
  }
  if (CraftableOnlyBox)
  {
    CraftableOnlyBox->SetBounds(
        {x + pad * 2 + searchW, curY, filterW, controlH});
  }
  if (BatchButton)
  {
    BatchButton->SetBounds(
        {x + pad * 3 + searchW + filterW, curY, batchW, controlH});
  }
  curY += controlH + pad / 2;

  if (Categories)
  {
    Categories->SetBounds({x + pad, curY, innerW, tabH});
  }
  curY += tabH + pad / 2;

  const int statusAvail = std::max(1, innerW - pad * 2);
  const int cancelW = std::min(Scaled(112), std::max(1, statusAvail / 4));
  const int progressW = std::min(Scaled(160), std::max(1, statusAvail / 3));
  const int statusW = std::max(1, statusAvail - cancelW - progressW);
  if (Status)
  {
    Status->SetBounds({x + pad, curY, statusW, statusH});
  }
  if (CraftProgressBar)
  {
    CraftProgressBar->SetBounds(
        {x + pad * 2 + statusW, curY + Scaled(2), progressW,
         std::max(Theme->ProgressBarHeight, statusH - Scaled(4))});
  }
  if (CancelCraftBtn)
  {
    CancelCraftBtn->SetBounds(
        {x + pad * 3 + statusW + progressW, curY, cancelW, statusH});
  }
  curY += statusH + pad;

  if (Scroll)
  {
    const GuiRect next{x + pad, curY, w - pad * 2,
                       std::max(0, y + h - curY - pad)};
    const auto previous = Scroll->GetBounds();
    Scroll->SetBounds(next);
    if (next.X != previous.X || next.Y != previous.Y ||
        next.W != previous.W || next.H != previous.H)
      Scroll->LayoutContent();
  }
}

void UCraftingScreen::RebuildList()
{
  std::vector<std::unique_ptr<UGuiWidget>> rows;
  const int pad = std::max(Scaled(8), Theme->Padding);
  const int slotSize = Theme->HotbarSlotSize;
  const int lineH = Theme->FontSizeBody + std::max(2, Theme->Padding / 2);
  const int height = std::max(slotSize + pad * 2, lineH * 3 + pad * 2);
  const int btnW = Scaled(96);
  const int btnH = std::max(Scaled(30), Theme->MenuButtonHeight - Scaled(4));
  const std::string queryLower = Utf8::ToLower(Search->GetText());
  auto normalizeSearch = [](std::string s)
  {
    std::replace(s.begin(), s.end(), '_', ' ');
    return s;
  };
  const std::string queryNorm = normalizeSearch(queryLower);
  const bool hasActor = ViewModel && ViewModel->HasControlledActor();
  for (const RecipeDefinition &recipe : Recipes.GetRecipes())
  {
    if (Category > 0 && recipe.Category != CategoriesText[Category])
      continue;
    const std::string outputName = FormatItemName(recipe.Output.Id);
    if (!queryNorm.empty() &&
        normalizeSearch(Utf8::ToLower(recipe.Id)).find(queryNorm) ==
            std::string::npos &&
        normalizeSearch(Utf8::ToLower(outputName)).find(queryNorm) ==
            std::string::npos)
      continue;

    const int effBatch = ResolveBatchCount(recipe);
    std::string unavailable = "No controlled creature";
    const bool available =
        hasActor &&
        ViewModel->CanCraftBatch(Recipes, recipe, effBatch, &unavailable);
    if (CraftableOnly && !available)
      continue;

    auto row = std::make_unique<RecipeRow>(Theme, recipe, height, slotSize,
                                           btnW, btnH, pad);
    auto icon = std::make_unique<UGuiSlot>(Theme);
    const int totalOut = recipe.Output.Count * effBatch;
    if (totalOut > 1)
      icon->SetCornerHint("x" + std::to_string(totalOut));
    row->ItemIcon = ViewModel && ViewModel->IsItemId(recipe.Output.Id);
    row->Icon = icon.get();
    row->AddChild(std::move(icon));

    const char *stationLabel =
        recipe.Station.empty() ? Tr("Hand") : Tr(recipe.Station.c_str());
    std::ostringstream label;
    label << totalOut << " x " << outputName << " [" << stationLabel << "]\n";
    for (size_t i = 0; i < recipe.Inputs.size(); ++i)
    {
      if (i)
        label << ", ";
      const auto &input = recipe.Inputs[i];
      label << (input.Count * effBatch) << "x " << FormatItemName(input.Id);
      if (!input.Alternatives.empty())
      {
        label << " (";
        for (size_t j = 0; j < input.Alternatives.size(); ++j)
        {
          if (j)
            label << "/";
          label << FormatItemName(input.Alternatives[j]);
        }
        label << ")";
      }
    }

    label << "\n"
          << (available ? std::string(Tr("Available"))
                        : LocalizeReason(unavailable));
    auto text = std::make_unique<UGuiLabel>(Theme, label.str());
    text->SetUseSecondaryColor(!available);
    row->Text = text.get();
    row->AddChild(std::move(text));

    auto craft =
        std::make_unique<UGuiButton>(Theme, available ? Tr("Craft") : Tr("Need"));
    craft->SetEnabled(available);
    craft->SetOnClick(RecipeAction{this, &recipe});
    row->Button = craft.get();
    row->AddChild(std::move(craft));
    rows.push_back(std::move(row));
  }

  Scroll->Content().GetChildrenMutable().swap(rows);
  Scroll->LayoutContent();
}

void UCraftingScreen::RefreshRecipeIcons()
{
  for (const auto &child : Scroll->Content().GetChildren())
  {
    auto &row = static_cast<RecipeRow &>(*child);
    if (!row.Icon->GetIconTexture())
      row.Icon->SetIconTexture(row.ItemIcon
          ? Icons->GetItemIconTexture(row.Recipe.Output.Id)
          : Icons->GetBlockIconTexture(row.Recipe.Output.Id));
  }
}

CraftingRowsStorage UCraftingScreen::InspectRowsStorage() const noexcept
{
  CraftingRowsStorage out;
  if (!Scroll || !Theme || !StlSourceStorage::SupportedProfile())
    return out;
  const auto &rows = Scroll->Content().GetChildren();
  const auto &recipes = Recipes.GetRecipes();
  StlSourceStorage widgets, children, text, callbacks, total;
  children.Buffer(rows.capacity(), sizeof(std::unique_ptr<UGuiWidget>));
  for (const auto &widget : rows)
  {
    if (!widget || typeid(*widget) != typeid(RecipeRow))
      return out;
    const auto &row = static_cast<const RecipeRow &>(*widget);
    const auto &kids = row.GetChildren();
    const auto knownRecipe = std::find_if(recipes.begin(), recipes.end(),
        [&](const auto &recipe) { return &recipe == &row.Recipe; });
    if (knownRecipe == recipes.end() || kids.size() != 3 || !row.Icon || !row.Text ||
        !row.Button || kids[0].get() != row.Icon || kids[1].get() != row.Text ||
        kids[2].get() != row.Button || typeid(*row.Icon) != typeid(UGuiSlot) ||
        typeid(*row.Text) != typeid(UGuiLabel) || typeid(*row.Button) != typeid(UGuiButton) ||
        !row.Icon->GetChildren().empty() || !row.Text->GetChildren().empty() ||
        !row.Button->GetChildren().empty() || row.Icon->GetOnClick() ||
        row.Icon->GetOnActivate() || row.Icon->GetOnBeginDrag())
      return out;
    const auto action = InspectKnownOwnerCallback<RecipeAction>(
        row.Button->GetOnClick(), this, true);
    if (!action.present || !action.supported ||
        row.Button->GetOnClick().target<RecipeAction>()->Recipe != &row.Recipe)
      return out;

    widgets.Add(sizeof(RecipeRow) + sizeof(UGuiSlot) + sizeof(UGuiLabel) + sizeof(UGuiButton));
    children.Buffer(kids.capacity(), sizeof(std::unique_ptr<UGuiWidget>));
    for (const auto &kid : kids)
      children.Buffer(kid->GetChildren().capacity(), sizeof(std::unique_ptr<UGuiWidget>));
    text.Text(row.Icon->GetLabel());
    text.Text(row.Icon->GetCornerHint());
    text.Text(row.Icon->GetCountHint());
    text.Text(row.Text->GetText());
    text.Text(row.Button->GetLabel());
    callbacks.Add(action.requests);
  }
  for (const auto *category : {&widgets, &children, &text, &callbacks})
  {
    total.Add(category->bytes.requested);
    total.bytes.supported &= category->bytes.supported;
  }
  out.rows = rows.size();
  out.widgetBytes = widgets.bytes.requested;
  out.childrenBytes = children.bytes.requested;
  out.textBytes = text.bytes.requested;
  out.callbackBytes = callbacks.bytes.requested;
  out.requested = total.bytes.requested;
  out.supported = total.bytes.supported;
  return out;
}

} // namespace cutum
