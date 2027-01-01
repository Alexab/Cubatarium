#include "Gui/Widgets/GuiDialogFrame.h"
#include "Gui/Core/GuiOwnerAction.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Layout/GuiLayout.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiTabBar.h"

#include <algorithm>

namespace cutum
{

UGuiDialogFrame::UGuiDialogFrame(const GuiTheme *theme) : Theme(theme) {}

UGuiTabBar *
UGuiDialogFrame::CreateTabBar(const std::vector<std::string> &labels,
                              std::function<void(int)> onTabChanged)
{
  auto tabs = std::make_unique<UGuiTabBar>(Theme);
  TabBar = tabs.get();
  TabBar->SetTabs(labels);
  OnTabChangedCallback = std::move(onTabChanged);
  TabBar->SetOnTabChanged(GuiOwnerAction{
      this, +[](UGuiDialogFrame *self, int tab) { self->OnTabSelected(tab); }});
  AddChild(std::move(tabs));
  return TabBar;
}

void UGuiDialogFrame::OnTabSelected(int tab)
{
  SetActivePage(tab);
  if (OnTabChangedCallback)
  {
    OnTabChangedCallback(tab);
  }
}

UGuiPanel &UGuiDialogFrame::AddScrollPage()
{
  if (!Scroll)
  {
    auto scroll = std::make_unique<UGuiScrollView>(Theme);
    Scroll = scroll.get();
    Scroll->SetScrollbarMode(ScrollbarMode);
    Scroll->SetAfterScrollLayout(GuiOwnerAction{
        this,
        +[](UGuiDialogFrame *self, UGuiScrollView &)
        { self->RelayoutVisiblePageContents(); }});
    AddChild(std::move(scroll));
  }
  auto page = std::make_unique<UGuiPanel>(Theme);
  page->SetDrawBackground(false);
  page->SetStackLayout(6, 0);
  UGuiPanel *raw = page.get();
  ScrollPages.push_back(raw);
  ScrollPageMeasureFns.push_back({});
  ScrollPageLayoutFns.push_back({});
  Scroll->Content().AddChild(std::move(page));
  return *raw;
}

UGuiWidget &UGuiDialogFrame::SetFixedBody(std::unique_ptr<UGuiWidget> body)
{
  FixedBody = body.get();
  AddChild(std::move(body));
  return *FixedBody;
}

UGuiButton &UGuiDialogFrame::AddFooterButton(std::unique_ptr<UGuiButton> Button)
{
  UGuiButton *raw = Button.get();
  FooterButtons.push_back(raw);
  AddChild(std::move(Button));
  return *raw;
}

void UGuiDialogFrame::SetActivePage(int index)
{
  if (ScrollPages.empty())
  {
    return;
  }
  ActivePage = std::clamp(index, 0, static_cast<int>(ScrollPages.size()) - 1);
  if (TabBar)
  {
    TabBar->SetActiveTab(ActivePage);
  }
  for (size_t i = 0; i < ScrollPages.size(); ++i)
  {
    ScrollPages[i]->SetVisible(static_cast<int>(i) == ActivePage);
  }
  if (Scroll)
  {
    Scroll->SetScrollY(0);
  }
  LayoutFrame();
}

void UGuiDialogFrame::RelayoutActivePage()
{
  if (!Scroll || ScrollPages.empty())
  {
    return;
  }
  LayoutScrollPages(Scroll->GetBounds());
}

void UGuiDialogFrame::SetScrollPageLayout(size_t pageIndex,
                                          PageMeasureFn measureFn,
                                          PageLayoutFn layoutFn)
{
  if (pageIndex >= ScrollPageMeasureFns.size() ||
      pageIndex >= ScrollPageLayoutFns.size())
  {
    return;
  }
  ScrollPageMeasureFns[pageIndex] = std::move(measureFn);
  ScrollPageLayoutFns[pageIndex] = std::move(layoutFn);
}

void UGuiDialogFrame::SetDrawScrollbar(bool draw)
{
  ScrollbarMode = draw ? GuiScrollbarMode::Auto : GuiScrollbarMode::Hidden;
  if (Scroll)
  {
    Scroll->SetScrollbarMode(ScrollbarMode);
  }
}

void UGuiDialogFrame::SetScrollbarMode(GuiScrollbarMode mode)
{
  ScrollbarMode = mode;
  if (Scroll)
  {
    Scroll->SetScrollbarMode(mode);
  }
}

void UGuiDialogFrame::LayoutScrollPages(const GuiRect &bodyArea)
{
  if (!Scroll)
  {
    return;
  }
  Scroll->SetBounds(bodyArea);
  for (UGuiPanel *page : ScrollPages)
  {
    if (!page || !page->IsVisible())
    {
      continue;
    }
    const auto it = std::find(ScrollPages.begin(), ScrollPages.end(), page);
    const size_t idx = it == ScrollPages.end()
                           ? 0
                           : static_cast<size_t>(it - ScrollPages.begin());
    int pageH = 0;
    if (idx < ScrollPageMeasureFns.size() && ScrollPageMeasureFns[idx])
    {
      pageH = std::max(
          0, ScrollPageMeasureFns[idx]({0, 0, bodyArea.W, bodyArea.H}));
    }
    else
    {
      std::vector<UGuiWidget *> inner;
      for (const auto &child : page->GetChildren())
      {
        inner.push_back(child.get());
      }
      const GuiRect measureArea{0, 0, bodyArea.W, 100000};
      pageH = UGuiLayout::StackVerticalMeasure(measureArea, 6, 0, inner);
    }
    page->SetBounds({0, 0, bodyArea.W, pageH});
  }
  Scroll->LayoutContent(6, 4);
  RelayoutVisiblePageContents();
}

void UGuiDialogFrame::RelayoutVisiblePageContents()
{
  const int contentPad = Theme ? Theme->ContentPad : 8;
  for (UGuiPanel *page : ScrollPages)
  {
    if (!page || !page->IsVisible())
    {
      continue;
    }
    const auto it = std::find(ScrollPages.begin(), ScrollPages.end(), page);
    const size_t idx = it == ScrollPages.end()
                           ? 0
                           : static_cast<size_t>(it - ScrollPages.begin());
    GuiRect pageBounds = page->GetBounds();
    if (Scroll)
    {
      const GuiRect contentBounds = Scroll->Content().GetBounds();
      const int availW = std::max(0, contentBounds.W - contentPad * 2);
      int pageH = pageBounds.H;
      if (idx < ScrollPageMeasureFns.size() && ScrollPageMeasureFns[idx])
      {
        pageH = std::max(
            0, ScrollPageMeasureFns[idx]({0, 0, availW, contentBounds.H}));
      }
      else
      {
        std::vector<UGuiWidget *> inner;
        for (const auto &child : page->GetChildren())
        {
          inner.push_back(child.get());
        }
        pageH = UGuiLayout::StackVerticalMeasure({0, 0, availW, 100000}, 6, 0,
                                                 inner);
      }
      pageBounds = {contentBounds.X + contentPad, contentBounds.Y + contentPad,
                    availW, pageH + contentPad};
      page->SetBounds(pageBounds);
    }
    const GuiRect innerBounds{pageBounds.X, pageBounds.Y, pageBounds.W,
                              std::max(0, pageBounds.H - contentPad)};
    if (idx < ScrollPageLayoutFns.size() && ScrollPageLayoutFns[idx])
    {
      ScrollPageLayoutFns[idx](innerBounds);
      continue;
    }
    std::vector<UGuiWidget *> inner;
    for (const auto &child : page->GetChildren())
    {
      inner.push_back(child.get());
    }
    UGuiLayout::StackVertical(innerBounds, 6, 0, inner);
  }
}

void UGuiDialogFrame::LayoutFrame()
{
  if (Bounds.W <= 0 || Bounds.H <= 0)
  {
    return;
  }
  GuiRect area = Bounds;
  int bodyY = area.Y;

  if (TabBar)
  {
    const int tabH = TabBar->GetPreferredHeight();
    TabBar->SetBounds({area.X, bodyY, area.W, tabH});
    bodyY += tabH + kTabGap;
  }

  const int footer_h = Theme ? Theme->FooterHeight : 44;
  const int footerY = area.Y + area.H - footer_h;
  const int bodyH = std::max(0, footerY - bodyY);
  const GuiRect bodyArea{area.X + 4, bodyY, std::max(0, area.W - 8), bodyH};

  if (Scroll)
  {
    LayoutScrollPages(bodyArea);
  }
  else if (FixedBody)
  {
    FixedBody->SetBounds(bodyArea);
  }

  if (!FooterButtons.empty())
  {
    const int pad = Theme ? Theme->Padding : 8;
    const int gap =
        Theme ? std::max(8, Theme->Padding + Theme->Padding / 2) : 12;
    GuiRect footer{area.X + pad, footerY + pad / 2,
                   std::max(0, area.W - pad * 2),
                   std::max(0, footer_h - pad)};
    std::vector<UGuiButton *> visibleBtns;
    visibleBtns.reserve(FooterButtons.size());
    for (UGuiButton *btn : FooterButtons)
    {
      if (btn && btn->IsVisible())
      {
        visibleBtns.push_back(btn);
      }
    }
    if (!visibleBtns.empty())
    {
      const int count = static_cast<int>(visibleBtns.size());
      const int defaultBtnW =
          Theme ? std::max(100, Theme->FontSizeBody * 7 + Theme->Padding * 2)
                : 100;
      const int maxPerBtn =
          std::max(1, (footer.W - gap * std::max(0, count - 1)) / count);
      const int btnW = std::min(defaultBtnW, maxPerBtn);
      int bx = footer.X;
      for (UGuiButton *btn : visibleBtns)
      {
        btn->SetBounds({bx, footer.Y, btnW, footer.H});
        bx += btnW + gap;
      }
    }
  }
}

void UGuiDialogFrame::CollectFocusables(std::vector<UGuiWidget *> &out)
{
  if (!Visible || !Enabled)
  {
    return;
  }
  if (TabBar && TabBar->CanFocus())
  {
    out.push_back(TabBar);
  }
  if (Scroll)
  {
    Scroll->CollectFocusables(out);
  }
  else if (FixedBody)
  {
    FixedBody->CollectFocusables(out);
  }
  for (UGuiButton *btn : FooterButtons)
  {
    if (btn && btn->IsVisible() && btn->IsEnabled() && btn->CanFocus())
    {
      out.push_back(btn);
    }
  }
}

UGuiWidget *UGuiDialogFrame::HitTest(int x, int y)
{
  return UGuiWidget::HitTest(x, y);
}

bool UGuiDialogFrame::OnKey(const GuiKeyEvent &event)
{
  if (FixedBody && FixedBody->OnKey(event))
  {
    return true;
  }
  if (TabBar && TabBar->OnKey(event))
  {
    return true;
  }
  if (Scroll && Scroll->OnKey(event))
  {
    return true;
  }
  for (UGuiButton *btn : FooterButtons)
  {
    if (btn && btn->OnKey(event))
    {
      return true;
    }
  }
  return false;
}

} // namespace cutum
