#include "Gui/Screens/NewWorldScreen.h"
#include "Core/Memory/CallbackStorageSource.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiOwnerAction.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiCheckList.h"
#include "Gui/Widgets/GuiCheckbox.h"
#include "Gui/Widgets/GuiDialogFrame.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiListView.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiScrollView.h"
#include "Gui/Widgets/GuiSlider.h"
#include "Gui/Widgets/GuiSliderField.h"
#include "Gui/Widgets/GuiTabBar.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "Gui/Widgets/GuiWindow.h"
#include "Gui/Widgets/ResourcePackPickerForm.h"
#include "Gui/Widgets/WorldGenSettingsForm.h"
#include "Gui/Widgets/WorldViewSettingsForm.h"
#include <type_traits>
#include <typeinfo>

namespace cutum
{

namespace
{

struct CreationCallbacks
{
  size_t count{}, bytes{};

  template <class Owner, class... Args>
  bool Add(const std::function<void(Args...)> &fn, const Owner *owner)
  {
    using Action = GuiOwnerAction<Owner, Args...>;
    const auto source = InspectKnownOwnerCallback<Action>(fn, owner, true);
    if (!source.supported || !source.present ||
        !fn.template target<Action>()->invoke ||
        source.requests > SIZE_MAX - bytes || count == SIZE_MAX)
    {
      return false;
    }
    ++count;
    bytes += source.requests;
    return true;
  }

  template <class Owner, class Result, class... Args>
  bool AddQuery(const std::function<Result(Args...)> &fn, const Owner *owner)
  {
    using Query = GuiOwnerQuery<Owner, Result, Args...>;
    const auto source = InspectKnownOwnerCallback<Query>(fn, owner, true);
    if (!source.supported || !source.present ||
        !fn.template target<Query>()->invoke ||
        source.requests > SIZE_MAX - bytes || count == SIZE_MAX)
    {
      return false;
    }
    ++count;
    bytes += source.requests;
    return true;
  }
};

} // namespace

bool UNewWorldScreen::InspectCallbacks(const UGuiContext &ctx,
                                       const IUGuiMenuHost *expected,
                                       size_t &count,
                                       size_t &bytes) const noexcept
{
  count = bytes = 0;
  if (!expected || expected != Host || Context != &ctx ||
      ctx.GetScreen() != this || typeid(*this) != typeid(UNewWorldScreen) ||
      !Root || typeid(*Root) != typeid(UGuiPanel) || !WorldForm || !ViewForm ||
      !PackForm)
  {
    return false;
  }
  const auto child =
      [](const UGuiWidget &parent, size_t index, size_t n, const auto *widget)
  {
    const auto &items = parent.GetChildren();
    return items.size() == n && widget && items[index].get() == widget &&
           typeid(*items[index]) ==
               typeid(std::remove_pointer_t<decltype(widget)>);
  };
  if (!child(*Root, 0, 1, Window) || !child(*Window, 0, 1, DialogFrame))
  {
    return false;
  }
  const auto &frame = *DialogFrame;
  if (frame.GetFixedBody() || !frame.GetTabBar() || !frame.GetScrollView() ||
      frame.GetScrollPages().size() != 3 ||
      frame.GetScrollPageMeasureFns().size() != 3 ||
      frame.GetScrollPageLayoutFns().size() != 3 ||
      frame.GetFooterButtons().size() != 2 ||
      frame.GetScrollPages()[0] != GeneralPage ||
      frame.GetScrollPages()[1] != WorldgenPage ||
      frame.GetScrollPages()[2] != ViewPacksPage ||
      !child(frame, 0, 4, frame.GetTabBar()) ||
      !child(frame, 1, 4, frame.GetScrollView()) ||
      !frame.GetScrollView()->GetChildren().empty() ||
      !child(frame.GetScrollView()->Content(), 0, 3, GeneralPage) ||
      !child(frame.GetScrollView()->Content(), 1, 3, WorldgenPage) ||
      !child(frame.GetScrollView()->Content(), 2, 3, ViewPacksPage))
  {
    return false;
  }

  CreationCallbacks actions;
  if (!actions.Add(frame.GetTabBar()->GetOnTabChanged(), &frame) ||
      !actions.Add(frame.GetOnTabChangedCallback(), this) ||
      !actions.Add(frame.GetScrollView()->GetAfterScrollLayout(), &frame))
  {
    return false;
  }
  for (size_t i = 0; i < 3; ++i)
  {
    if (!actions.AddQuery(frame.GetScrollPageMeasureFns()[i], this) ||
        !actions.Add(frame.GetScrollPageLayoutFns()[i], this))
    {
      return false;
    }
  }
  for (size_t i = 0; i < 2; ++i)
  {
    const auto *button = frame.GetFooterButtons()[i];
    if (!child(frame, i + 2, 4, button) || !button->GetChildren().empty() ||
        !actions.Add(button->GetOnClick(), this))
    {
      return false;
    }
  }
  if (!actions.Add(WorldForm->GetOnLayoutChanged(), this) ||
      !actions.Add(ViewForm->GetOnLayoutChanged(), this) ||
      !actions.Add(PackForm->GetOnLayoutChanged(), this))
  {
    return false;
  }

  // Hidden pages and controls still own callbacks. Walk all three pages.
  size_t sliders{}, boxes{}, lists{}, packs{}, buttons{}, inputs{};
  const auto visit = [&](auto &self, const UGuiWidget &node,
                         unsigned depth) -> bool
  {
    if (typeid(node) == typeid(UGuiPanel))
    {
      if (depth > 3)
      {
        return false;
      }
      for (const auto &item : node.GetChildren())
      {
        if (!item || !self(self, *item, depth + 1))
        {
          return false;
        }
      }
      return true;
    }
    if (typeid(node) == typeid(UGuiSliderField))
    {
      const auto &field = static_cast<const UGuiSliderField &>(node);
      ++sliders;
      return child(field, 0, 3, field.GetSlider()) &&
             child(field, 1, 3, field.GetInput()) &&
             child(field, 2, 3, field.GetResetButton()) &&
             field.GetSlider()->GetChildren().empty() &&
             field.GetInput()->GetChildren().empty() &&
             field.GetResetButton()->GetChildren().empty() &&
             !field.GetOnChanged() && !field.GetSlider()->GetOnCommit() &&
             actions.Add(field.GetSlider()->GetOnValueChanged(), &field) &&
             actions.Add(field.GetInput()->GetOnEdited(), &field) &&
             actions.Add(field.GetResetButton()->GetOnClick(), &field);
    }
    if (!node.GetChildren().empty())
    {
      return false;
    }
    if (typeid(node) == typeid(UGuiLabel))
    {
      return true;
    }
    if (typeid(node) == typeid(UGuiButton))
    {
      ++buttons;
      const auto &btn = static_cast<const UGuiButton &>(node);
      return WorldForm->IsResetPresetButton(&btn) &&
             actions.Add(btn.GetOnClick(), WorldForm.get());
    }
    if (typeid(node) == typeid(UGuiTextInput))
    {
      ++inputs;
      const auto &in = static_cast<const UGuiTextInput &>(node);
      return !in.GetOnEdited() && !in.GetOnSubmit();
    }
    if (typeid(node) == typeid(UGuiListView))
    {
      ++lists;
      const auto &list = static_cast<const UGuiListView &>(node);
      if (list.GetBorrowedItems() || list.GetOnItemActivated())
      {
        return false;
      }
      if (&list == GameModeList)
      {
        return actions.Add(list.GetOnSelectionChanged(), this);
      }
      if (&list == DifficultyList || WorldForm->IsCaveStyleList(&list))
      {
        return !list.GetOnSelectionChanged();
      }
      if (&list == ViewForm->GetProjectionList())
      {
        return actions.Add(list.GetOnSelectionChanged(), ViewForm.get());
      }
      return WorldForm->IsOwnedCallbackList(&list) &&
             actions.Add(list.GetOnSelectionChanged(), WorldForm.get());
    }
    if (typeid(node) == typeid(UGuiCheckList))
    {
      ++packs;
      const auto &list = static_cast<const UGuiCheckList &>(node);
      return (&list == PackForm->GetPrimaryList() ||
              &list == PackForm->GetSecondaryList()) &&
             actions.Add(list.GetOnChanged(), PackForm.get());
    }
    if (typeid(node) != typeid(UGuiCheckbox))
    {
      return false;
    }
    ++boxes;
    const auto &box = static_cast<const UGuiCheckbox &>(node);
    if (&box == ViewForm->GetShowFpWieldCheckbox() ||
        &box == AllowCheatsCheckbox)
    {
      return !box.GetOnChanged() && !box.GetOnDescriptionHover();
    }
    const bool hint = WorldForm->IsTerrainQualityHintCheckbox(&box);
    return actions.Add(box.GetOnChanged(), WorldForm.get()) &&
           (hint ? actions.Add(box.GetOnDescriptionHover(), WorldForm.get())
                 : !box.GetOnDescriptionHover());
  };
  for (const UGuiPanel *page : {GeneralPage, WorldgenPage, ViewPacksPage})
  {
    if (!visit(visit, *page, 0))
    {
      return false;
    }
  }
  if (sliders != 22 || boxes != 17 || lists != 8 || packs != 2 ||
      buttons != 1 || inputs != 2)
  {
    return false;
  }
  count = actions.count;
  bytes = actions.bytes;
  return true;
}

} // namespace cutum
