#include "Gui/Widgets/GuiWidget.h"
#include "Gui/Core/GuiRenderer.h"

#include <algorithm>

namespace cutum
{

void UGuiWidget::UpdateLayout(const GuiRect &parentClientArea)
{
  if (Bounds.W <= 0 && Bounds.H <= 0)
  {
    Bounds = parentClientArea;
  }
  else
  {
    if (Bounds.W <= 0)
    {
      Bounds.W = std::max(1, parentClientArea.W);
    }
    if (Bounds.H <= 0)
    {
      Bounds.H = std::max(1, parentClientArea.H);
    }
  }
  const GuiRect childClient = Bounds.Inset(0);
  for (auto &child : Children)
  {
    child->UpdateLayout(childClient);
  }
}

void UGuiWidget::Update(double dt)
{
  for (auto &child : Children)
  {
    child->Update(dt);
  }
}

void UGuiWidget::Draw(IUGuiRenderer &renderer)
{
  if (!Visible)
  {
    return;
  }
  const bool clip = ClipChildren && Bounds.W > 0 && Bounds.H > 0;
  if (clip)
  {
    renderer.PushClipRect(Bounds);
  }
  bool hasNonZeroZ = false;
  for (const auto &child : Children)
  {
    if (child->GetZOrder() != 0)
    {
      hasNonZeroZ = true;
      break;
    }
  }
  if (!hasNonZeroZ)
  {
    for (auto &child : Children)
    {
      child->Draw(renderer);
    }
  }
  else
  {
    std::vector<UGuiWidget *> sorted;
    sorted.reserve(Children.size());
    for (auto &child : Children)
    {
      sorted.push_back(child.get());
    }
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const UGuiWidget *a, const UGuiWidget *b)
                     { return a->GetZOrder() < b->GetZOrder(); });
    for (UGuiWidget *child : sorted)
    {
      child->Draw(renderer);
    }
  }
  if (clip)
  {
    renderer.PopClipRect();
  }
}

UGuiWidget *UGuiWidget::AddChild(std::unique_ptr<UGuiWidget> child)
{
  Children.push_back(std::move(child));
  return Children.back().get();
}

void UGuiWidget::ClearChildren() { Children.clear(); }

bool UGuiWidget::Activate() { return false; }

void UGuiWidget::CollectFocusables(std::vector<UGuiWidget *> &out)
{
  if (!Visible || !Enabled)
  {
    return;
  }
  if (CanFocus())
  {
    out.push_back(this);
    return;
  }
  for (auto &child : Children)
  {
    child->CollectFocusables(out);
  }
}

UGuiWidget *UGuiWidget::HitTest(int x, int y)
{
  if (!Visible || !Bounds.Contains(x, y))
  {
    return nullptr;
  }
  bool hasNonZeroZ = false;
  for (const auto &child : Children)
  {
    if (child->GetZOrder() != 0)
    {
      hasNonZeroZ = true;
      break;
    }
  }
  if (!hasNonZeroZ)
  {
    for (auto it = Children.rbegin(); it != Children.rend(); ++it)
    {
      if (UGuiWidget *hit = (*it)->HitTest(x, y))
      {
        return hit;
      }
    }
    return this;
  }
  std::vector<UGuiWidget *> sorted;
  sorted.reserve(Children.size());
  for (auto &child : Children)
  {
    sorted.push_back(child.get());
  }
  std::stable_sort(sorted.begin(), sorted.end(),
                   [](const UGuiWidget *a, const UGuiWidget *b)
                   { return a->GetZOrder() < b->GetZOrder(); });
  for (auto it = sorted.rbegin(); it != sorted.rend(); ++it)
  {
    if (UGuiWidget *hit = (*it)->HitTest(x, y))
    {
      return hit;
    }
  }
  return this;
}

UGuiWidget *UGuiWidget::HitTestFocusable(int x, int y)
{
  if (!Visible || !Enabled || !Bounds.Contains(x, y))
  {
    return nullptr;
  }
  bool hasNonZeroZ = false;
  for (const auto &child : Children)
  {
    if (child->GetZOrder() != 0)
    {
      hasNonZeroZ = true;
      break;
    }
  }
  if (!hasNonZeroZ)
  {
    for (auto it = Children.rbegin(); it != Children.rend(); ++it)
    {
      if (UGuiWidget *hit = (*it)->HitTestFocusable(x, y))
      {
        return hit;
      }
    }
    return CanFocus() ? this : nullptr;
  }
  std::vector<UGuiWidget *> sorted;
  sorted.reserve(Children.size());
  for (auto &child : Children)
  {
    sorted.push_back(child.get());
  }
  std::stable_sort(sorted.begin(), sorted.end(),
                   [](const UGuiWidget *a, const UGuiWidget *b)
                   { return a->GetZOrder() < b->GetZOrder(); });
  for (auto it = sorted.rbegin(); it != sorted.rend(); ++it)
  {
    if (UGuiWidget *hit = (*it)->HitTestFocusable(x, y))
    {
      return hit;
    }
  }
  return CanFocus() ? this : nullptr;
}

bool UGuiWidget::OnMouseDown(const GuiMouseEvent &event)
{
  for (auto it = Children.rbegin(); it != Children.rend(); ++it)
  {
    if (!(*it)->IsVisible())
    {
      continue;
    }
    if ((*it)->OnMouseDown(event))
    {
      return true;
    }
  }
  return false;
}

bool UGuiWidget::OnMouseUp(const GuiMouseEvent &event)
{
  for (auto it = Children.rbegin(); it != Children.rend(); ++it)
  {
    if (!(*it)->IsVisible())
    {
      continue;
    }
    if ((*it)->OnMouseUp(event))
    {
      return true;
    }
  }
  return false;
}

bool UGuiWidget::OnMouseMove(const GuiMouseEvent &event)
{
  for (auto it = Children.rbegin(); it != Children.rend(); ++it)
  {
    if (!(*it)->IsVisible())
    {
      continue;
    }
    if ((*it)->OnMouseMove(event))
    {
      return true;
    }
  }
  return false;
}

bool UGuiWidget::OnKey(const GuiKeyEvent &event)
{
  for (auto it = Children.rbegin(); it != Children.rend(); ++it)
  {
    if ((*it)->OnKey(event))
    {
      return true;
    }
  }
  return false;
}

bool UGuiWidget::OnChar(const GuiCharEvent &event)
{
  for (auto it = Children.rbegin(); it != Children.rend(); ++it)
  {
    if ((*it)->OnChar(event))
    {
      return true;
    }
  }
  return false;
}

bool UGuiWidget::OnScroll(const GuiScrollEvent &event)
{
  for (auto it = Children.rbegin(); it != Children.rend(); ++it)
  {
    if ((*it)->OnScroll(event))
    {
      return true;
    }
  }
  return false;
}

bool UGuiWidget::ScrollAtPoint(int x, int y, const GuiScrollEvent &event)
{
  if (!Visible || !Bounds.Contains(x, y))
  {
    return false;
  }
  for (auto it = Children.rbegin(); it != Children.rend(); ++it)
  {
    if ((*it)->ScrollAtPoint(x, y, event))
    {
      return true;
    }
  }
  return false;
}

} // namespace cutum
