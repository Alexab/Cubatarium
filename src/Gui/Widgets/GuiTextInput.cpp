#include "Gui/Widgets/GuiTextInput.h"
#include "Gui/Core/GuiFocus.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Core/GuiTheme.h"
#ifdef __ANDROID__
#include "android_soft_keyboard.h"
#endif

#include "Gui/Core/GuiKeyCodes.h"
#include <algorithm>
#include <glm/glm.hpp>

namespace cutum
{

namespace
{

bool IsUtf8Continuation(unsigned char byte)
{
  return (byte & 0xc0u) == 0x80u;
}

size_t PrevUtf8Boundary(const std::string &s, size_t pos)
{
  if (pos == 0)
  {
    return 0;
  }
  size_t i = std::min(pos, s.size()) - 1;
  while (i > 0 && IsUtf8Continuation(static_cast<unsigned char>(s[i])))
  {
    --i;
  }
  return i;
}

size_t NextUtf8Boundary(const std::string &s, size_t pos)
{
  if (pos >= s.size())
  {
    return s.size();
  }
  size_t i = pos + 1;
  while (i < s.size() && IsUtf8Continuation(static_cast<unsigned char>(s[i])))
  {
    ++i;
  }
  return i;
}

std::string EncodeUtf8Codepoint(unsigned int cp)
{
  std::string out;
  if (cp < 0x80u)
  {
    out.push_back(static_cast<char>(cp));
  }
  else if (cp < 0x800u)
  {
    out.push_back(static_cast<char>(0xc0u | (cp >> 6)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
  }
  else if (cp < 0x10000u)
  {
    out.push_back(static_cast<char>(0xe0u | (cp >> 12)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
  }
  else if (cp <= 0x10ffffu)
  {
    out.push_back(static_cast<char>(0xf0u | (cp >> 18)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3fu)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
  }
  return out;
}

std::string SanitizeUtf8Input(std::string_view input, size_t maxBytes)
{
  std::string out;
  out.reserve(std::min(input.size(), maxBytes));
  size_t i = 0;
  while (i < input.size() && out.size() < maxBytes)
  {
    const unsigned char b0 = static_cast<unsigned char>(input[i]);
    if (b0 >= 32 && b0 < 127)
    {
      out.push_back(static_cast<char>(b0));
      ++i;
      continue;
    }
    if (b0 == '\t')
    {
      if (!out.empty() && out.back() != ' ')
      {
        out.push_back(' ');
      }
      ++i;
      continue;
    }
    if (b0 < 0x80u)
    {
      ++i;
      continue;
    }
    size_t seqLen = 0;
    if ((b0 & 0xe0u) == 0xc0u)
    {
      seqLen = 2;
    }
    else if ((b0 & 0xf0u) == 0xe0u)
    {
      seqLen = 3;
    }
    else if ((b0 & 0xf8u) == 0xf0u)
    {
      seqLen = 4;
    }
    if (seqLen == 0 || i + seqLen > input.size())
    {
      ++i;
      continue;
    }
    bool valid = true;
    for (size_t k = 1; k < seqLen; ++k)
    {
      if (!IsUtf8Continuation(static_cast<unsigned char>(input[i + k])))
      {
        valid = false;
        break;
      }
    }
    if (!valid)
    {
      ++i;
      continue;
    }
    if (out.size() + seqLen > maxBytes)
    {
      break;
    }
    out.append(input.data() + i, seqLen);
    i += seqLen;
  }
  return out;
}

} // namespace

UGuiTextInput::UGuiTextInput(const GuiTheme *theme) : Theme(theme) {}

int UGuiTextInput::GetPreferredHeight() const
{
  return Theme ? Theme->FontSizeBody + Theme->Padding * 2 : 28;
}

int UGuiTextInput::TextPadding() const { return Theme ? Theme->Padding : 8; }

int UGuiTextInput::TextLeft() const { return Bounds.X + TextPadding(); }

GuiRect UGuiTextInput::TextClipRect() const
{
  return Bounds.Inset(TextPadding());
}

int UGuiTextInput::TextLineHeight(IUGuiRenderer &renderer) const
{
  const int measured = renderer.MeasureTextHeight("Ag");
  if (measured > 0)
  {
    return measured;
  }
  return Theme ? Theme->FontSizeBody : 16;
}

int UGuiTextInput::TextTopY(IUGuiRenderer &renderer) const
{
  const int lineH = TextLineHeight(renderer);
  return Bounds.Y + std::max(0, (Bounds.H - lineH) / 2);
}

bool UGuiTextInput::CanFocus() const { return Enabled && Visible; }

size_t UGuiTextInput::SelMin() const { return std::min(SelAnchor, SelEnd); }

size_t UGuiTextInput::SelMax() const { return std::max(SelAnchor, SelEnd); }

bool UGuiTextInput::HasSelection() const { return SelMin() < SelMax(); }

void UGuiTextInput::ClearSelection() { SelAnchor = SelEnd = CaretPos; }

void UGuiTextInput::NotifyEdited()
{
  if (!ProgrammaticChange && OnEdited)
  {
    OnEdited();
  }
}

void UGuiTextInput::SetText(const std::string &text)
{
  auto sanitized = SanitizeUtf8Input(text, kMaxLength);
  ProgrammaticChange = true;
  Buffer = std::move(sanitized);
  CaretPos = Buffer.size();
  ClearSelection();
  ScrollX = 0;
  ProgrammaticChange = false;
}

void UGuiTextInput::DeleteSelection()
{
  if (!HasSelection())
  {
    return;
  }
  const size_t a = SelMin();
  const size_t b = SelMax();
  Buffer.erase(a, b - a);
  CaretPos = a;
  ClearSelection();
}

void UGuiTextInput::InsertText(const std::string &text)
{
  if (text.empty())
  {
    return;
  }
  DeleteSelection();
  const size_t room =
      kMaxLength > Buffer.size() ? kMaxLength - Buffer.size() : 0;
  if (room == 0)
  {
    return;
  }
  const std::string chunk = SanitizeUtf8Input(text, room);
  if (chunk.empty())
  {
    return;
  }
  Buffer.insert(CaretPos, chunk);
  CaretPos += chunk.size();
  ClearSelection();
  NotifyEdited();
}

size_t UGuiTextInput::CaretIndexFromX(int mouseX, IUGuiRenderer &renderer) const
{
  const int left = TextLeft() - ScrollX;
  const int relX = mouseX - left;
  if (relX <= 0)
  {
    return 0;
  }
  size_t pos = 0;
  int prevW = 0;
  while (pos < Buffer.size())
  {
    const size_t next = NextUtf8Boundary(Buffer, pos);
    const int nextW = renderer.MeasureTextWidth(Buffer.substr(0, next));
    if (relX < (prevW + nextW) / 2)
    {
      return pos;
    }
    prevW = nextW;
    pos = next;
  }
  return Buffer.size();
}

void UGuiTextInput::EnsureCaretVisible(IUGuiRenderer &renderer)
{
  const GuiRect clip = TextClipRect();
  if (clip.W <= 0)
  {
    return;
  }
  const int textWidth = renderer.MeasureTextWidth(Buffer);
  if (textWidth <= clip.W)
  {
    ScrollX = 0;
    return;
  }
  const int caretRel = renderer.MeasureTextWidth(Buffer.substr(0, CaretPos));
  const int selStartRel =
      HasSelection()
          ? renderer.MeasureTextWidth(Buffer.substr(0, SelMin()))
          : caretRel;
  const int selEndRel =
      HasSelection()
          ? renderer.MeasureTextWidth(Buffer.substr(0, SelMax()))
          : caretRel;
  const int focusStart = std::min(selStartRel, caretRel);
  const int focusEnd = std::max(selEndRel, caretRel);
  if (focusStart < ScrollX)
  {
    ScrollX = focusStart;
  }
  if (focusEnd > ScrollX + clip.W - 4)
  {
    ScrollX = std::max(0, focusEnd - clip.W + 4);
  }
  const int maxScroll = std::max(0, textWidth - clip.W);
  ScrollX = std::clamp(ScrollX, 0, maxScroll);
}

std::string UGuiTextInput::GetSelectedText() const
{
  if (!HasSelection())
  {
    return {};
  }
  return Buffer.substr(SelMin(), SelMax() - SelMin());
}

void UGuiTextInput::SelectAll()
{
  SelAnchor = 0;
  SelEnd = Buffer.size();
  CaretPos = Buffer.size();
}

void UGuiTextInput::CopySelectionToClipboard()
{
  if (!Clipboard)
  {
    return;
  }
  std::string text = GetSelectedText();
  if (text.empty())
  {
    text = Buffer;
  }
  Clipboard->SetString(text);
}

void UGuiTextInput::CutSelectionToClipboard()
{
  CopySelectionToClipboard();
  if (HasSelection())
  {
    DeleteSelection();
    NotifyEdited();
  }
}

void UGuiTextInput::PasteFromClipboard()
{
  if (!Clipboard)
  {
    return;
  }
  const size_t afterDelete =
      HasSelection() ? Buffer.size() - (SelMax() - SelMin()) : Buffer.size();
  const size_t room = kMaxLength > afterDelete ? kMaxLength - afterDelete : 0;
  InsertText(SanitizeUtf8Input(Clipboard->GetString(), room));
}

bool UGuiTextInput::HandleEditShortcut(const GuiKeyEvent &event)
{
  if (!Focused || !Enabled)
  {
    return false;
  }
  if (event.Action != GuiKeyAction::Press &&
      event.Action != GuiKeyAction::Repeat)
  {
    return false;
  }
  if ((event.Mods & GuiKey::ModControl) == 0)
  {
    return false;
  }
  if (event.KeyCode == GuiKey::A)
  {
    SelectAll();
    return true;
  }
  if (event.KeyCode == GuiKey::C)
  {
    CopySelectionToClipboard();
    return true;
  }
  if (event.KeyCode == GuiKey::X)
  {
    CutSelectionToClipboard();
    return true;
  }
  if (event.KeyCode == GuiKey::V)
  {
    PasteFromClipboard();
    return true;
  }
  return false;
}

void UGuiTextInput::Draw(IUGuiRenderer &renderer)
{
  if (!Visible || !Theme)
  {
    return;
  }
  EnsureCaretVisible(renderer);
  renderer.DrawFilledRect(Bounds, Enabled ? Theme->ButtonNormal
                                          : Theme->ButtonDisabled);
  const GuiRect clip = TextClipRect();
  const int top = TextTopY(renderer);
  const int lineH = TextLineHeight(renderer);
  const int textX = TextLeft() - ScrollX;
  renderer.PushClipRect(clip);
  if (HasSelection())
  {
    const int x0 = textX + renderer.MeasureTextWidth(Buffer.substr(0, SelMin()));
    const int x1 = textX + renderer.MeasureTextWidth(Buffer.substr(0, SelMax()));
    renderer.DrawFilledRect({x0, top, std::max(1, x1 - x0), lineH},
                            Theme->SlotSelectedFill);
  }
  if (Buffer.empty() && !Placeholder.empty())
  {
    renderer.DrawText(Placeholder, TextLeft(), top, Theme->TextSecondary);
  }
  else
  {
    renderer.DrawText(Buffer, textX, top,
                      Enabled ? Theme->TextPrimary : Theme->TextSecondary);
  }
  if (Focused && Enabled && !HasSelection())
  {
    const int cx = textX + renderer.MeasureTextWidth(Buffer.substr(0, CaretPos));
    const glm::vec4 caretColor(Theme->TextPrimary, 1.0f);
    renderer.DrawFilledRect({cx, top, 2, lineH}, caretColor);
  }
  renderer.PopClipRect();
  renderer.DrawBorderRect(Bounds,
                          Focused ? Theme->SlotSelected : Theme->PanelBorder,
                          Theme->BorderThickness);
  if (HasFocusHighlight())
  {
    DrawWidgetFocusRing(renderer, *Theme, Bounds);
  }
}

bool UGuiTextInput::PointerDown(const GuiMouseEvent &event,
                                IUGuiRenderer &renderer)
{
  if (!Visible || !Enabled || event.Button != GuiMouseButton::Left ||
      !Bounds.Contains(event.X, event.Y))
  {
    return false;
  }
  Focused = true;
  DraggingSelection = true;
#ifdef __ANDROID__
  AndroidSoftKeyboardSetTarget(this);
#endif
  CaretPos = CaretIndexFromX(event.X, renderer);
  SelAnchor = SelEnd = CaretPos;
  EnsureCaretVisible(renderer);
  return true;
}

bool UGuiTextInput::PointerMove(const GuiMouseEvent &event,
                                IUGuiRenderer &renderer)
{
  if (!DraggingSelection || !Focused)
  {
    return false;
  }
  CaretPos = CaretIndexFromX(event.X, renderer);
  SelEnd = CaretPos;
  EnsureCaretVisible(renderer);
  return true;
}

bool UGuiTextInput::OnMouseDown(const GuiMouseEvent &event)
{
  if (!Visible || !Enabled)
  {
    return false;
  }
  return Bounds.Contains(event.X, event.Y);
}

bool UGuiTextInput::OnMouseUp(const GuiMouseEvent &event)
{
  (void)event;
  DraggingSelection = false;
  return Focused;
}

bool UGuiTextInput::OnMouseMove(const GuiMouseEvent &event)
{
  (void)event;
  return DraggingSelection && Focused;
}

bool UGuiTextInput::OnChar(const GuiCharEvent &event)
{
  if (!Focused || !Enabled)
  {
    return false;
  }
  if (event.Codepoint >= 32 && event.Codepoint != 127 &&
      event.Codepoint <= 0x10ffffu)
  {
    const std::string encoded = EncodeUtf8Codepoint(event.Codepoint);
    if (encoded.empty())
    {
      return false;
    }
    const size_t afterDelete =
        HasSelection() ? Buffer.size() - (SelMax() - SelMin()) : Buffer.size();
    if (afterDelete + encoded.size() > kMaxLength)
    {
      return true;
    }
    DeleteSelection();
    Buffer.insert(CaretPos, encoded);
    CaretPos += encoded.size();
    ClearSelection();
    NotifyEdited();
    return true;
  }
  return false;
}

bool UGuiTextInput::OnKey(const GuiKeyEvent &event)
{
  if (!Focused || !Enabled)
  {
    return false;
  }
  if (HandleEditShortcut(event))
  {
    return true;
  }
  if (event.Action != GuiKeyAction::Press &&
      event.Action != GuiKeyAction::Repeat)
  {
    return false;
  }
  const bool shift = (event.Mods & GuiKey::ModShift) != 0;

  if (event.KeyCode == GuiKey::Enter || event.KeyCode == GuiKey::KpEnter)
  {
    if (OnSubmit)
    {
      OnSubmit();
      return true;
    }
    return false;
  }
  if (event.KeyCode == GuiKey::Delete)
  {
    if (HasSelection())
    {
      DeleteSelection();
    }
    else if (CaretPos < Buffer.size())
    {
      const size_t next = NextUtf8Boundary(Buffer, CaretPos);
      Buffer.erase(CaretPos, next - CaretPos);
    }
    NotifyEdited();
    return true;
  }
  if (event.KeyCode == GuiKey::Backspace)
  {
    if (HasSelection())
    {
      DeleteSelection();
    }
    else if (CaretPos > 0)
    {
      const size_t prev = PrevUtf8Boundary(Buffer, CaretPos);
      Buffer.erase(prev, CaretPos - prev);
      CaretPos = prev;
      ClearSelection();
    }
    NotifyEdited();
    return true;
  }
  if (event.KeyCode == GuiKey::Left)
  {
    if (CaretPos > 0)
    {
      CaretPos = PrevUtf8Boundary(Buffer, CaretPos);
    }
    if (shift)
    {
      SelEnd = CaretPos;
    }
    else
    {
      ClearSelection();
    }
    return true;
  }
  if (event.KeyCode == GuiKey::Right)
  {
    if (CaretPos < Buffer.size())
    {
      CaretPos = NextUtf8Boundary(Buffer, CaretPos);
    }
    if (shift)
    {
      SelEnd = CaretPos;
    }
    else
    {
      ClearSelection();
    }
    return true;
  }
  if (event.KeyCode == GuiKey::Home)
  {
    CaretPos = 0;
    if (shift)
    {
      SelEnd = 0;
    }
    else
    {
      ClearSelection();
    }
    return true;
  }
  if (event.KeyCode == GuiKey::End)
  {
    CaretPos = Buffer.size();
    if (shift)
    {
      SelEnd = CaretPos;
    }
    else
    {
      ClearSelection();
    }
    return true;
  }
  return false;
}

} // namespace cutum
