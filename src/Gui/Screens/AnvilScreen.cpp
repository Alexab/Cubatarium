#include "Gui/Screens/AnvilScreen.h"
#include "Core/Memory/CallbackStorageSource.h"
#include "Core/Memory/StlSourceStorage.h"

#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Interfaces/IUGuiIconSource.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiSlot.h"
#include "Items/ItemDefinition.h"
#include "ResourcePacks/BlockNameUtil.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <new>
#include <type_traits>
#include <typeinfo>

namespace cutum
{

struct UAnvilScreen::RepairAction
{
  UAnvilScreen *owner;
  void operator()() const { owner->RequestRepair(); }
};

namespace
{
std::string FormatItem(const InventoryEntryRef &entry,
                       const ItemDefinition *definition, bool creative,
                       const UGuiContext *ctx)
{
  auto tr = [ctx](const char *label) -> const char * {
    return ctx ? ctx->Tr(label) : label;
  };
  std::string out = (definition && !definition->DisplayName.empty())
                        ? definition->DisplayName
                        : HumanizeBlockName(entry.Id);
  const int durPct = std::clamp(
      static_cast<int>(std::round((1.f - entry.wear) * 100.f)), 0, 100);
  out += '\n';
  out += tr("Durability");
  out += ": ";
  out += std::to_string(durPct);
  out += '%';
  if (entry.broken)
  {
    out += " (";
    out += tr("broken");
    out += ')';
  }
  if (definition && !definition->Repair.Materials.empty())
  {
    if (creative)
    {
      out += '\n';
      out += tr("Cost: ");
      out += tr("Free (Creative)");
    }
    else
    {
      out += '\n';
      out += tr("Cost: ");
      out += "1 x ";
      const auto &materials = definition->Repair.Materials;
      for (size_t i = 0; i < materials.size(); ++i)
      {
        if (i)
          out += tr(" or ");
        out += HumanizeBlockName(materials[i]);
      }
    }
    const float nextWear = std::max(0.f, entry.wear - definition->Repair.Amount);
    const int afterDurPct = std::clamp(
        static_cast<int>(std::round((1.f - nextWear) * 100.f)), 0, 100);
    out += '\n';
    out += tr("After repair: ");
    out += std::to_string(afterDurPct);
    out += '%';
  }
  return out;
}
} // namespace

UAnvilScreen::UAnvilScreen(IUAnvilViewModel *viewModel, IUGuiIconSource *icons)
    : ViewModel(viewModel), Icons(icons)
{
}

UAnvilScreen::~UAnvilScreen() = default;

void UAnvilScreen::Build(UGuiContext &ctx)
{
  const auto *theme = &ctx.GetTheme();
  auto panel = std::make_unique<UGuiPanel>(theme);
  panel->SetDrawBackground(true);
  panel->SetZOrder(20);
  panel->SetVisible(Visible);
  panel->ReserveChildren(5);

  auto title = std::make_unique<UGuiLabel>(theme, Tr("Anvil"));
  auto *nextTitle = title.get();
  panel->AddChild(std::move(title));

  auto slot = std::make_unique<UGuiSlot>(theme);
  auto *nextSlot = slot.get();
  if (ItemSlot)
  {
    slot->SetIconTexture(ItemSlot->GetIconTexture());
    slot->SetWearProgress(DisplayedWear);
    slot->SetBroken(DisplayedBroken);
  }
  panel->AddChild(std::move(slot));

  auto item = std::make_unique<UGuiLabel>(
      theme, ItemLabel ? ItemLabel->GetText() : std::string(Tr("No item")));
  auto *nextItem = item.get();
  item->SetUseSecondaryColor(true);
  panel->AddChild(std::move(item));

  auto status = std::make_unique<UGuiLabel>(theme, Status ? Status->GetText() : "");
  auto *nextStatus = status.get();
  status->SetUseSecondaryColor(true);
  panel->AddChild(std::move(status));

  auto repair = std::make_unique<UGuiButton>(theme, Tr("Repair"));
  auto *nextRepair = repair.get();
  if (RepairBtn)
  {
    repair->SetEnabled(RepairBtn->IsEnabled());
  }
  repair->SetOnClick(RepairAction{this});
  panel->AddChild(std::move(repair));

  Theme = theme;
  Panel = panel.get();
  Title = nextTitle;
  ItemSlot = nextSlot;
  ItemLabel = nextItem;
  Status = nextStatus;
  RepairBtn = nextRepair;
  Root = std::move(panel);
  Relayout();
}

void UAnvilScreen::OnViewportChanged(int width, int height)
{
  UGuiScreenBase::OnViewportChanged(width, height);
  Relayout();
}

void UAnvilScreen::RelayoutOnMetricsChange()
{
  Relayout();
}

void UAnvilScreen::ResetForWorldChange()
{
  PendingRepair.reset();
  Display = ItemDisplay::Initial;
  DisplayedDefinitions = nullptr;
  std::string{}.swap(DisplayedId);
  if (ItemSlot)
    ItemSlot->SetIconTexture(0);
  if (Status)
    Status->ClearText();
}

void UAnvilScreen::SetViewModel(IUAnvilViewModel *viewModel)
{
  if (ViewModel == viewModel)
    return;
  ViewModel = viewModel;
  ResetForWorldChange();
}

void UAnvilScreen::SetVisible(bool visible)
{
  Visible = visible;
  if (Root)
    Root->SetVisible(visible);
  if (!Visible)
  {
    PendingRepair.reset();
    if (RepairBtn)
      RepairBtn->ClearPressState();
    if (ItemSlot)
      ItemSlot->SetIconTexture(0);
    return;
  }
  Relayout();
  Update(0);
}

void UAnvilScreen::Toggle() { SetVisible(!Visible); }

void UAnvilScreen::Update(double /*dt*/) try
{
  if (Visible)
  {
    FinishRepair();
    Refresh();
  }
}
catch (const std::bad_alloc &)
{
  // A pending operation or display can be retried on the next frame.
}

void UAnvilScreen::Relayout()
{
  if (!Panel || !Theme)
  {
    return;
  }
  const int pad = std::max(Scaled(10), Theme->Padding * 2);
  const int outerMargin = Scaled(16);
  const int w = std::max(Scaled(300), std::min(ViewportW - outerMargin, Scaled(600)));
  const int titleH = std::max(Scaled(26), Theme->TitleBarHeight + Theme->Padding);
  const int slotSize = Theme->HotbarSlotSize;
  const int lineH = Theme->FontSizeBody + std::max(2, Theme->Padding / 2);
  const int preferredInfoH =
      std::max(slotSize + Scaled(8), lineH * 4 + Theme->Padding * 2);
  const int statusH = std::max(Scaled(26), lineH + Theme->Padding * 2);
  const int btnH = std::max(Scaled(34), Theme->MenuButtonHeight);
  const int desiredH =
      pad + titleH + pad + preferredInfoH + pad / 2 + statusH + pad + btnH + pad;
  const int h = std::max(Scaled(220), std::min(ViewportH - outerMargin, desiredH));
  const int x = ContentOffsetX + (ViewportW - w) / 2;
  const int y = ContentOffsetY + (ViewportH - h) / 2;
  Panel->SetBounds({x, y, w, h});

  const int btnY = y + h - pad - btnH;
  const int statusY = std::max(y + pad, btnY - pad - statusH);
  int curY = y + pad;
  if (Title)
  {
    Title->SetBounds({x + pad, curY, w - pad * 2, titleH});
  }
  curY += titleH + pad;
  const int infoH = std::max(
      0, std::min(preferredInfoH, statusY - pad / 2 - curY));
  const int clampedSlot = std::min(slotSize, infoH);
  if (ItemSlot)
  {
    ItemSlot->SetBounds({x + pad, curY, clampedSlot, clampedSlot});
  }
  if (ItemLabel)
  {
    const int labelX = x + pad + clampedSlot + pad;
    ItemLabel->SetBounds({labelX, curY,
                          std::max(0, x + w - pad - labelX), infoH});
  }
  if (Status)
  {
    Status->SetBounds({x + pad, statusY, w - pad * 2, statusH});
  }
  if (RepairBtn)
  {
    const int btnInset = pad + Scaled(16);
    RepairBtn->SetBounds(
        {x + btnInset, btnY, std::max(Scaled(120), w - btnInset * 2), btnH});
  }
}

void UAnvilScreen::Refresh()
{
  if (!ItemSlot || !ItemLabel)
    return;
  const AnvilActiveItemSnapshot snap =
      ViewModel ? ViewModel->QueryActiveItem() : AnvilActiveItemSnapshot{};
  const auto next = snap.Display == AnvilActiveItemSnapshot::State::NoWorld
                        ? ItemDisplay::NoWorld
                    : snap.Display == AnvilActiveItemSnapshot::State::NoActor
                        ? ItemDisplay::NoActor
                    : snap.Display == AnvilActiveItemSnapshot::State::NoItem ||
                              !snap.Entry
                        ? ItemDisplay::NoItem
                        : ItemDisplay::Item;
  if (next != ItemDisplay::Item)
  {
    if (next == Display)
      return;
    std::string text = next == ItemDisplay::NoWorld ? Tr("No world")
                     : next == ItemDisplay::NoActor ? Tr("No controlled creature")
                     : Tr("Hold a repairable item");
    ItemLabel->SwapText(text);
    std::string{}.swap(DisplayedId);
    DisplayedDefinitions = nullptr;
    DisplayedWear = 0.f;
    DisplayedBroken = false;
    ItemSlot->SetIconTexture(0);
    ItemSlot->SetBroken(false);
    ItemSlot->SetWearProgress(0.f);
    if (RepairBtn)
      RepairBtn->SetEnabled(false);
    Display = next;
    return;
  }

  const InventoryEntryRef *entry = snap.Entry;
  if (Display == ItemDisplay::Item &&
      DisplayedDefinitions == snap.DefinitionsToken &&
      DisplayedRevision == snap.DefinitionsRevision &&
      DisplayedId == entry->Id && DisplayedWear == entry->wear &&
      DisplayedBroken == entry->broken)
  {
    ItemSlot->SetIconTexture(Icons ? Icons->GetEntryIcon(*entry) : 0);
    return;
  }

  auto id = entry->Id;
  auto label = FormatItem(*entry, snap.Definition, snap.Creative, Context);
  const auto texture = Icons ? Icons->GetEntryIcon(*entry) : 0;
  ItemLabel->SwapText(label);
  DisplayedId.swap(id);
  DisplayedDefinitions = snap.DefinitionsToken;
  DisplayedRevision = snap.DefinitionsRevision;
  DisplayedWear = entry->wear;
  DisplayedBroken = entry->broken;
  ItemSlot->SetIconTexture(texture);
  ItemSlot->SetBroken(DisplayedBroken);
  ItemSlot->SetWearProgress(DisplayedWear);
  if (RepairBtn)
  {
    const bool canRepairItem =
        snap.Definition && !snap.Definition->Repair.Materials.empty() &&
        entry->wear > 0.001f;
    RepairBtn->SetEnabled(canRepairItem);
  }
  Display = next;
}

void UAnvilScreen::RequestRepair() try
{
  if (!Visible || !Status || PendingRepair)
    return;
  if (!ViewModel || !ViewModel->HasActiveWorld())
  {
    Status->SetText(Tr("No world"));
    return;
  }
  const AnvilRepairTarget target = ViewModel->CaptureRepairTarget();
  if (!target.Valid)
  {
    Status->SetText(Tr("Cannot repair"));
    return;
  }
  PendingRepair = target;
  FinishRepair();
  Refresh();
}
catch (const std::bad_alloc &)
{
  // Keep the accepted target pending if preparation was incomplete.
}

void UAnvilScreen::FinishRepair()
{
  if (!PendingRepair)
    return;
  const auto request = *PendingRepair;
  std::string result =
      ViewModel ? ViewModel->ExecuteRepair(request) : std::string(Tr("Cannot repair"));
  if (Context && Context->GetLanguage() != UiLanguage::English)
  {
    std::string translated(Tr(result.c_str()));
    result.swap(translated);
  }
  PendingRepair.reset();
  Status->SwapText(result);
}

AnvilScreenStorage UAnvilScreen::InspectOwnedStorage(
    const UGuiContext &context, const IUAnvilViewModel *viewModel,
    const IUGuiIconSource *icons) const noexcept
{
  AnvilScreenStorage out;
  out.pending = PendingRepair.has_value();
  const auto *theme = &context.GetTheme();
  if (typeid(*this) != typeid(UAnvilScreen) || Context != &context ||
      ViewModel != viewModel || Icons != icons || Theme != theme || !Root ||
      Root.get() != Panel || typeid(*Root) != typeid(UGuiPanel) ||
      Panel->GetTheme() != theme || Panel->IsVisible() != Visible)
    return out;

  const auto &children = Panel->GetChildren();
  const auto matches = [theme](const auto &child, const auto *alias)
  {
    using Widget = std::remove_cv_t<std::remove_pointer_t<decltype(alias)>>;
    return child && child.get() == alias && typeid(*child) == typeid(Widget) &&
           child->GetChildren().empty() && alias->GetTheme() == theme;
  };
  if (children.size() != 5 || !matches(children[0], Title) ||
      !matches(children[1], ItemSlot) || !matches(children[2], ItemLabel) ||
      !matches(children[3], Status) || !matches(children[4], RepairBtn) ||
      ItemSlot->GetOnClick() || ItemSlot->GetOnActivate() ||
      ItemSlot->GetOnBeginDrag())
    return out;

  const bool profile = StlSourceStorage::SupportedProfile();
  const auto action = InspectKnownOwnerCallback<RepairAction>(
      RepairBtn->GetOnClick(), this, profile);
  StlSourceStorage backing, text, total;
  backing.Buffer(children.capacity(), sizeof(std::unique_ptr<UGuiWidget>));
  for (const auto &child : children)
    backing.Buffer(child->GetChildren().capacity(), sizeof(std::unique_ptr<UGuiWidget>));
  for (const auto *label : {Title, ItemLabel, Status})
    text.Text(label->GetText());
  text.Text(RepairBtn->GetLabel());
  text.Text(ItemSlot->GetLabel());
  text.Text(ItemSlot->GetCornerHint());
  text.Text(ItemSlot->GetCountHint());
  text.Text(DisplayedId);
  out.screenBytes = sizeof(*this);
  out.widgets = 1 + children.size();
  out.widgetBytes = sizeof(UGuiPanel) + sizeof(UGuiSlot) + 3 * sizeof(UGuiLabel) + sizeof(UGuiButton);
  out.childrenBytes = backing.bytes.requested;
  out.textBytes = text.bytes.requested;
  out.callbackBytes = action.requests;
  for (const auto bytes : {out.screenBytes, out.widgetBytes, out.childrenBytes, out.textBytes, out.callbackBytes})
    total.Add(bytes);
  out.requested = total.bytes.requested;
  out.supported = action.present && action.supported && backing.bytes.supported &&
                  text.bytes.supported && total.bytes.supported;
  return out;
}

} // namespace cutum
