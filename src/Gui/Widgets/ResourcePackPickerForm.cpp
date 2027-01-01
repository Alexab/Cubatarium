#include "Gui/Widgets/ResourcePackPickerForm.h"
#include "Gui/Core/GuiOwnerAction.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Core/UiText.h"
#include "Gui/Widgets/GuiCheckList.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include <algorithm>
#include <sstream>

namespace cutum
{

namespace
{

constexpr int kVisibleRows = 5;

int HintHeight(const GuiTheme *theme)
{
  if (!theme)
  {
    return 28;
  }
  const int lineH = theme->FontSizeBody + std::max(2, theme->Padding / 2);
  return lineH + theme->Padding;
}

int HintListGap(const GuiTheme *theme)
{
  return theme ? std::max(6, theme->Padding / 2) : 6;
}

int WarnHeight(const GuiTheme *theme)
{
  return theme ? theme->FontSizeBody * 2 + theme->Padding : 36;
}

int PadPx(const GuiTheme *theme)
{
  return theme ? std::max(6, theme->Padding) : 6;
}

int ColumnGapPx(const GuiTheme *theme)
{
  return theme ? std::max(10, theme->Padding * 3 / 2) : 12;
}

bool UseHorizontalColumns(const GuiTheme *theme, int areaW)
{
  const int breakpoint = theme ? std::max(480, theme->FontSizeBody * 38) : 640;
  return areaW >= breakpoint;
}

} // namespace

UResourcePackPickerForm::UResourcePackPickerForm(const GuiTheme *theme,
                                                 UiLanguage language)
    : Theme(theme), Language(language)
{
}

int UResourcePackPickerForm::VisibleListHeight(const GuiTheme *theme)
{
  return kVisibleRows * UGuiScrollableListBase::ComputeRowHeightForTheme(theme);
}

std::string
UResourcePackPickerForm::FormatPackLabel(const InstalledPackInfo &pack)
{
  std::ostringstream oss;
  oss << pack.DisplayName << " (" << pack.Resolution << "px, priority "
      << pack.Priority;
  if (!pack.License.empty())
  {
    oss << ", " << pack.License;
  }
  oss << ')';
  return oss.str();
}

std::vector<InstalledPackInfo> UResourcePackPickerForm::FilterByRole(
    const std::vector<InstalledPackInfo> &packs, WorldgenRole role)
{
  std::vector<InstalledPackInfo> out;
  for (const auto &pack : packs)
  {
    if (pack.Role == role)
    {
      out.push_back(pack);
    }
  }
  return out;
}

void UResourcePackPickerForm::SetPacks(
    const std::vector<InstalledPackInfo> &packs)
{
  InstalledPacks = packs;
  SyncListItems();
}

void UResourcePackPickerForm::SetSelection(
    const ResourcePackSelection &selection)
{
  Selection = selection;
  if (PrimaryList)
  {
    PrimaryList->SetCheckedIds(Selection.Primary);
  }
  if (SecondaryList)
  {
    SecondaryList->SetCheckedIds(Selection.Secondary);
  }
}

void UResourcePackPickerForm::SetSelection(
    const std::vector<std::string> &selectedIds)
{
  ResourcePackSelection selection;
  selection.Primary = selectedIds;
  SetSelection(selection);
}

ResourcePackSelection UResourcePackPickerForm::ReadSelection() const
{
  ResourcePackSelection result = Selection;
  if (PrimaryList)
  {
    result.Primary = PrimaryList->GetCheckedIds();
  }
  if (SecondaryList)
  {
    result.Secondary = SecondaryList->GetCheckedIds();
  }
  // The owner determines how unqualified worldgen block names are resolved.
  // The first selected primary pack is the UI's effective owner (the primary
  // list is reorderable), so never carry an owner from an earlier selection.
  result.WorldgenOwner =
      result.Primary.empty() ? std::string{} : result.Primary.front();
  return result;
}

bool UResourcePackPickerForm::HasValidPrimarySelection() const
{
  return !ReadSelection().Primary.empty();
}

bool UResourcePackPickerForm::HasValidSelection() const
{
  const ResourcePackSelection current = ReadSelection();
  if (current.Primary.empty())
  {
    return false;
  }

  std::vector<std::string> enabled = current.Primary;
  enabled.insert(enabled.end(), current.Secondary.begin(),
                 current.Secondary.end());
  for (const std::string &id : enabled)
  {
    const auto pack = std::find_if(
        InstalledPacks.begin(), InstalledPacks.end(),
        [&](const InstalledPackInfo &item) { return item.Id == id; });
    if (pack == InstalledPacks.end())
    {
      return false;
    }
    for (const std::string &dep : pack->Depends)
    {
      if (std::find(enabled.begin(), enabled.end(), dep) == enabled.end())
      {
        return false;
      }
    }
    for (const std::string &conflict : pack->Conflicts)
    {
      if (std::find(enabled.begin(), enabled.end(), conflict) != enabled.end())
      {
        return false;
      }
    }
  }
  return true;
}

void UResourcePackPickerForm::SetOnLayoutChanged(std::function<void()> handler)
{
  OnLayoutChanged = std::move(handler);
}

void UResourcePackPickerForm::SyncListItems()
{
  const auto primaryPacks =
      FilterByRole(InstalledPacks, WorldgenRole::Primary);
  const auto secondaryPacks =
      FilterByRole(InstalledPacks, WorldgenRole::Secondary);

  auto fillList = [](UGuiCheckList *list,
                     const std::vector<InstalledPackInfo> &packs,
                     const std::vector<std::string> &checked) {
    if (!list)
    {
      return;
    }
    std::vector<GuiCheckListItem> items;
    items.reserve(packs.size());
    for (const auto &pack : packs)
    {
      GuiCheckListItem item;
      item.Id = pack.Id;
      item.Label = FormatPackLabel(pack);
      items.push_back(std::move(item));
    }
    list->SetItems(std::move(items));
    list->SetCheckedIds(checked);
  };

  fillList(PrimaryList, primaryPacks, Selection.Primary);
  fillList(SecondaryList, secondaryPacks, Selection.Secondary);

  auto wireList = [this](UGuiCheckList *list) {
    if (!list)
    {
      return;
    }
    list->SetOnChanged(GuiOwnerAction{this, +[](UResourcePackPickerForm *self) { self->UpdateWarnings(); }});
  };
  wireList(PrimaryList);
  wireList(SecondaryList);
  UpdateWarnings();

  if (HasLastLayoutArea && LastLayoutArea.W > 0)
  {
    Layout(LastLayoutArea);
  }

  const auto tr = [this](const char *label)
  { return UiText::Translate(Language, label); };

  if (PrimaryHintLabel)
  {
    std::ostringstream hint;
    hint << tr("Primary packs (required, ") << primaryPacks.size()
         << tr(" available) — worldgen blocks");
    PrimaryHintLabel->SetText(hint.str());
  }
  if (SecondaryHintLabel)
  {
    std::ostringstream hint;
    hint << tr("Secondary packs (optional, ") << secondaryPacks.size()
         << tr(" available) — extra blocks only");
    SecondaryHintLabel->SetText(hint.str());
  }
  if (PriorityHintLabel)
  {
    PriorityHintLabel->SetText(
        tr("Higher in the list = higher priority. Drag rows or Ctrl+Up/Down to reorder."));
  }
}

void UResourcePackPickerForm::UpdateWarnings()
{
  if (!WarningLabel)
  {
    return;
  }
  const auto tr = [this](const char *label)
  { return UiText::Translate(Language, label); };
  const ResourcePackSelection current = ReadSelection();
  std::vector<std::string> enabled = current.Primary;
  enabled.insert(enabled.end(), current.Secondary.begin(),
                 current.Secondary.end());

  auto findPack = [&](const std::string &id) -> const InstalledPackInfo * {
    for (const auto &pack : InstalledPacks)
    {
      if (pack.Id == id)
      {
        return &pack;
      }
    }
    return nullptr;
  };

  std::vector<std::string> warnings;
  if (current.Primary.empty())
  {
    warnings.push_back(tr("select at least one primary pack"));
  }
  for (const std::string &id : enabled)
  {
    const InstalledPackInfo *pack = findPack(id);
    if (!pack)
    {
      continue;
    }
    for (const std::string &dep : pack->Depends)
    {
      if (std::find(enabled.begin(), enabled.end(), dep) == enabled.end())
      {
        warnings.push_back(pack->Id + tr(" requires ") + dep);
      }
    }
    for (const std::string &conflict : pack->Conflicts)
    {
      if (std::find(enabled.begin(), enabled.end(), conflict) != enabled.end())
      {
        warnings.push_back(pack->Id + tr(" conflicts with ") + conflict);
      }
    }
  }

  if (warnings.empty())
  {
    WarningLabel->SetText("");
    WarningLabel->SetVisible(false);
  }
  else
  {
    std::ostringstream oss;
    oss << tr("WARN: ");
    for (size_t i = 0; i < warnings.size(); ++i)
    {
      if (i > 0)
      {
        oss << "; ";
      }
      oss << warnings[i];
    }
    WarningLabel->SetText(oss.str());
    WarningLabel->SetVisible(true);
  }
  if (HasLastLayoutArea && LastLayoutArea.W > 0)
  {
    Layout(LastLayoutArea);
  }
  if (OnLayoutChanged)
  {
    OnLayoutChanged();
  }
}

void UResourcePackPickerForm::BuildInto(UGuiPanel &panel)
{
  if (!Built)
  {
    auto container = std::make_unique<UGuiPanel>(Theme);
    container->SetDrawBackground(false);
    ContainerPanel = container.get();
    UGuiPanel &root = *ContainerPanel;

    const auto tr = [this](const char *label)
    { return UiText::Translate(Language, label); };

    auto priorityHint = std::make_unique<UGuiLabel>(
        Theme, tr("Higher in the list = higher priority. Drag rows or Ctrl+Up/Down to reorder."));
    priorityHint->SetUseSecondaryColor(true);
    PriorityHintLabel = priorityHint.get();
    root.AddChild(std::move(priorityHint));

    auto primaryHint = std::make_unique<UGuiLabel>(Theme, tr("Primary packs"));
    PrimaryHintLabel = primaryHint.get();
    root.AddChild(std::move(primaryHint));

    auto primaryList = std::make_unique<UGuiCheckList>(Theme);
    primaryList->SetVisibleRowCount(kVisibleRows);
    PrimaryList = primaryList.get();
    root.AddChild(std::move(primaryList));

    auto secondaryHint =
        std::make_unique<UGuiLabel>(Theme, tr("Secondary packs"));
    SecondaryHintLabel = secondaryHint.get();
    root.AddChild(std::move(secondaryHint));

    auto secondaryList = std::make_unique<UGuiCheckList>(Theme);
    secondaryList->SetVisibleRowCount(kVisibleRows);
    SecondaryList = secondaryList.get();
    root.AddChild(std::move(secondaryList));

    auto warn = std::make_unique<UGuiLabel>(Theme, "");
    warn->SetVisible(false);
    WarningLabel = warn.get();
    root.AddChild(std::move(warn));

    panel.AddChild(std::move(container));
    Built = true;

    const int listH = VisibleListHeight(Theme);
    if (PrimaryList)
    {
      PrimaryList->SetBounds({0, 0, 400, listH});
    }
    if (SecondaryList)
    {
      SecondaryList->SetBounds({0, 0, 400, listH});
    }
  }
  SyncListItems();
}

int UResourcePackPickerForm::MeasureHeight(const GuiRect &area) const
{
  const int hintH = HintHeight(Theme);
  const int hintGap = HintListGap(Theme);
  const int warnH = WarnHeight(Theme);
  const int pad = PadPx(Theme);
  const int warnExtra =
      (WarningLabel && WarningLabel->IsVisible()) ? warnH : 0;
  const int listH = VisibleListHeight(Theme);
  const int columnBlockH = hintH + hintGap + listH + pad;
  if (UseHorizontalColumns(Theme, area.W))
  {
    return hintH + hintGap + columnBlockH + warnExtra;
  }
  return hintH + hintGap + columnBlockH * 2 + warnExtra;
}

void UResourcePackPickerForm::Layout(const GuiRect &area) const
{
  LastLayoutArea = area;
  HasLastLayoutArea = area.W > 0;
  if (ContainerPanel)
  {
    ContainerPanel->SetBounds(area);
  }

  const int hintH = HintHeight(Theme);
  const int hintGap = HintListGap(Theme);
  const int warnH = WarnHeight(Theme);
  const int pad = PadPx(Theme);
  const int colGap = ColumnGapPx(Theme);
  const int listH = VisibleListHeight(Theme);
  int y = area.Y;
  if (PriorityHintLabel)
  {
    PriorityHintLabel->SetBounds({area.X, y, area.W, hintH});
    y += hintH + hintGap;
  }

  if (UseHorizontalColumns(Theme, area.W))
  {
    const int colW = std::max(1, (area.W - colGap) / 2);
    const int leftX = area.X;
    const int rightX = area.X + colW + colGap;
    if (PrimaryHintLabel)
    {
      PrimaryHintLabel->SetBounds({leftX, y, colW, hintH});
    }
    if (SecondaryHintLabel)
    {
      SecondaryHintLabel->SetBounds({rightX, y, colW, hintH});
    }
    y += hintH + hintGap;
    if (PrimaryList)
    {
      PrimaryList->SetBounds({leftX, y, colW, listH});
    }
    if (SecondaryList)
    {
      SecondaryList->SetBounds({rightX, y, colW, listH});
    }
    y += listH + pad;
  }
  else
  {
    if (PrimaryHintLabel)
    {
      PrimaryHintLabel->SetBounds({area.X, y, area.W, hintH});
      y += hintH + hintGap;
    }
    if (PrimaryList)
    {
      PrimaryList->SetBounds({area.X, y, area.W, listH});
      y += listH + pad;
    }
    if (SecondaryHintLabel)
    {
      SecondaryHintLabel->SetBounds({area.X, y, area.W, hintH});
      y += hintH + hintGap;
    }
    if (SecondaryList)
    {
      SecondaryList->SetBounds({area.X, y, area.W, listH});
      y += listH + pad;
    }
  }

  if (WarningLabel && WarningLabel->IsVisible())
  {
    WarningLabel->SetBounds({area.X, y, area.W, warnH});
  }
}

} // namespace cutum
