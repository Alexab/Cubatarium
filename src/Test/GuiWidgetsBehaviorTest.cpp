#include "Gui/Core/GuiFocus.h"
#include "Gui/Core/GuiInputRouter.h"
#include "Gui/Core/GuiKeyCodes.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Interfaces/IUGuiClipboard.h"
#include "Gui/Layout/GuiLayout.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiCheckList.h"
#include "Gui/Widgets/GuiCheckbox.h"
#include "Gui/Widgets/GuiDialogFrame.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiListView.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiProgressBar.h"
#include "Gui/Widgets/GuiScrollView.h"
#include "Gui/Widgets/GuiSlider.h"
#include "Gui/Widgets/GuiSliderField.h"
#include "Gui/Widgets/GuiTabBar.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "Gui/Widgets/ThrowSettingsForm.h"
#include "Test/TestSupport.h"

#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace cutum
{

namespace
{
cutum::GuiRect gLastFilledRect{};
cutum::GuiRect gLastCenteredRect{};
glm::vec4 gLastFilledColor{};
glm::vec3 gLastTextColor{};
} // namespace

// Headless stubs for UGuiRenderer and its batches so widget behavior tests
// run without an OpenGL context.
UGuiQuadBatch::UGuiQuadBatch() = default;
UGuiQuadBatch::~UGuiQuadBatch() = default;
UGuiTexturedQuadBatch::UGuiTexturedQuadBatch() = default;
UGuiTexturedQuadBatch::~UGuiTexturedQuadBatch() = default;
UGuiRenderer::UGuiRenderer() = default;
UGuiRenderer::~UGuiRenderer() = default;
void UGuiRenderer::BeginFrame(int, int) {}
void UGuiRenderer::EndFrame() {}
void UGuiRenderer::DrawFilledRect(const GuiRect &rect, const glm::vec4 &color)
{
  gLastFilledRect = rect;
  gLastFilledColor = color;
}
void UGuiRenderer::DrawBorderRect(const GuiRect &, const glm::vec4 &, int) {}
void UGuiRenderer::DrawTexturedRect(const GuiRect &, GLuint, const glm::vec4 &)
{
}
void UGuiRenderer::DrawText(const std::string &, int, int,
                            const glm::vec3 &color)
{
  gLastTextColor = color;
}
void UGuiRenderer::DrawTextAlpha(const std::string &, int, int,
                                 const glm::vec4 &color)
{
  gLastTextColor = glm::vec3(color.r, color.g, color.b);
}
void UGuiRenderer::DrawTextCenteredInRect(const GuiRect &rect,
                                          const std::string &,
                                          const glm::vec3 &color)
{
  gLastCenteredRect = rect;
  gLastTextColor = color;
}
int UGuiRenderer::MeasureTextWidth(const std::string &text) const
{
  int glyphs = 0;
  for (unsigned char c : text)
  {
    if ((c & 0xc0u) != 0x80u)
    {
      ++glyphs;
    }
  }
  return glyphs * 8;
}
int UGuiRenderer::MeasureTextHeight(const std::string &) const { return 16; }
void UGuiRenderer::PushClipRect(const GuiRect &) {}
void UGuiRenderer::PopClipRect() {}

} // namespace cutum

namespace
{

constexpr const char *kTestName = "gui_widgets_behavior_test";
static constexpr cutum::test::FatalExpectations Expect{kTestName};

class UMockClipboard final : public cutum::IUGuiClipboard
{
public:
  std::string GetString() const override { return Text; }
  void SetString(const std::string &text) override { Text = text; }
  std::string Text;
};

class UDtProbeWidget final : public cutum::UGuiWidget
{
public:
  void Update(double dt) override
  {
    AccumulatedDt += dt;
    UGuiWidget::Update(dt);
  }
  double AccumulatedDt{0.0};
};

void TestUpdatePropagatesDtThroughPanelsAndScrollView()
{
  const cutum::GuiTheme theme = cutum::DefaultGuiTheme();
  cutum::UGuiPanel root(&theme);
  auto scroll = std::make_unique<cutum::UGuiScrollView>(&theme);
  auto probe = std::make_unique<UDtProbeWidget>();
  auto *probePtr = probe.get();
  scroll->Content().AddChild(std::move(probe));
  root.AddChild(std::move(scroll));

  root.Update(0.25);
  Expect(std::fabs(probePtr->AccumulatedDt - 0.25) < 1e-9,
         "Update(dt) forwards non-zero dt through panel and scroll view");
}

void TestHitTestRespectsReverseOrderForEqualZ()
{
  const cutum::GuiTheme theme = cutum::DefaultGuiTheme();
  cutum::UGuiPanel root(&theme);
  root.SetBounds({0, 0, 200, 200});

  auto bottom = std::make_unique<cutum::UGuiButton>(&theme, "Bottom");
  bottom->SetBounds({10, 10, 100, 40});
  auto *bottomPtr = bottom.get();

  auto top = std::make_unique<cutum::UGuiButton>(&theme, "Top");
  top->SetBounds({10, 10, 100, 40});
  auto *topPtr = top.get();

  root.AddChild(std::move(bottom));
  root.AddChild(std::move(top));

  Expect(root.HitTest(20, 20) == topPtr,
         "later sibling with equal ZOrder wins HitTest");

  bottomPtr->SetZOrder(5);
  Expect(root.HitTest(20, 20) == bottomPtr,
         "higher ZOrder sibling wins HitTest");
}

void TestInputRouterMouseLeaveAndHiddenFocus()
{
  const cutum::GuiTheme theme = cutum::DefaultGuiTheme();
  cutum::UGuiPanel root(&theme);
  root.SetBounds({0, 0, 300, 200});

  auto checkbox = std::make_unique<cutum::UGuiCheckbox>(&theme, "Opt");
  checkbox->SetBounds({10, 10, 120, 30});
  checkbox->SetDescription("Hint text");
  std::string lastHint = "unset";
  checkbox->SetOnDescriptionHover([&](const std::string &h) { lastHint = h; });
  root.AddChild(std::move(checkbox));

  auto input = std::make_unique<cutum::UGuiTextInput>(&theme);
  input->SetBounds({10, 60, 120, 30});
  auto *inputPtr = input.get();
  root.AddChild(std::move(input));

  cutum::UGuiInputRouter router;
  cutum::UGuiRenderer renderer;
  router.SetRenderer(&renderer);
  router.SetRoot(&root);

  router.OnMouseMove({20, 20, cutum::GuiMouseButton::Left, false});
  Expect(lastHint == "Hint text", "hovering checkbox fires description");

  router.OnMouseMove({250, 150, cutum::GuiMouseButton::Left, false});
  Expect(lastHint.empty(),
         "leaving checkbox invokes OnMouseLeave and clears description");

  router.OnMouseDown({20, 70, cutum::GuiMouseButton::Left, true});
  Expect(inputPtr->IsFocused(), "clicking text input focuses it");
  inputPtr->SetVisible(false);
  Expect(!router.OnChar({'a'}),
         "typing into hidden focused widget is rejected");
  Expect(!inputPtr->IsFocused(), "hidden widget loses keyboard focus");
}

void TestButtonRequiresReleaseInsideBounds()
{
  const cutum::GuiTheme theme = cutum::DefaultGuiTheme();
  cutum::UGuiButton button(&theme, "Click");
  button.SetBounds({10, 10, 80, 30});
  int clicks = 0;
  button.SetOnClick([&] { ++clicks; });

  Expect(button.OnMouseDown({12, 12, cutum::GuiMouseButton::Left, true}),
         "button presses inside bounds");
  button.OnMouseUp({5, 12, cutum::GuiMouseButton::Left, false});
  Expect(clicks == 0, "releasing outside button bounds does not trigger click");

  Expect(button.OnMouseDown({20, 20, cutum::GuiMouseButton::Left, true}),
         "button presses inside bounds again");
  button.OnMouseUp({25, 22, cutum::GuiMouseButton::Left, false});
  Expect(clicks == 1, "releasing inside button bounds triggers click");
}

void TestTabBarLeftClickEdgeAndKeyboard()
{
  const cutum::GuiTheme theme = cutum::DefaultGuiTheme();
  cutum::UGuiTabBar tabs(&theme);
  tabs.SetTabs({"One", "Two", "Three"});
  tabs.SetBounds({0, 0, 100, 28}); // 100 % 3 == 1

  Expect(!tabs.OnMouseDown({50, 10, cutum::GuiMouseButton::Right, true}),
         "right click does not switch tab");
  Expect(tabs.GetActiveTab() == 0, "active tab unchanged after right click");

  Expect(tabs.OnMouseDown({99, 10, cutum::GuiMouseButton::Left, true}),
         "last pixel hits last tab without dead gap");
  Expect(tabs.GetActiveTab() == 2, "clicking right edge selects last tab");

  Expect(tabs.CanFocus(), "tab bar is keyboard focusable");
  Expect(tabs.OnKey({cutum::GuiKey::Left, cutum::GuiKeyAction::Press, 0}),
         "Left arrow switches tab");
  Expect(tabs.GetActiveTab() == 1, "Left arrow moved to previous tab");
}

void TestTextInputShiftDigitUtf8AndClipboard()
{
  const cutum::GuiTheme theme = cutum::DefaultGuiTheme();
  cutum::UGuiTextInput input(&theme);
  UMockClipboard clipboard;
  input.SetClipboard(&clipboard);
  input.SetFocused(true);

  // Shift+1: OnKey should not insert '1', only OnChar('!') inserts '!'.
  input.OnKey({cutum::GuiKey::Digit0 + 1, cutum::GuiKeyAction::Press,
               cutum::GuiKey::ModShift});
  input.OnChar({'!'});
  Expect(input.GetText() == "!",
         "Shift+Digit produces single '!' without duplicate '1!'");

  // UTF-8 Cyrillic input + Backspace deletes whole multi-byte character.
  input.OnChar({0x041Fu}); // П
  input.OnChar({0x0440u}); // р
  Expect(input.GetText() == std::string("!") + "\xD0\x9F\xD1\x80",
         "UTF-8 Cyrillic codepoints encode properly");
  input.OnKey({cutum::GuiKey::Backspace, cutum::GuiKeyAction::Press, 0});
  Expect(input.GetText() == std::string("!") + "\xD0\x9F",
         "Backspace removes one full UTF-8 codepoint");

  // Clipboard round-trip.
  input.OnKey({cutum::GuiKey::A, cutum::GuiKeyAction::Press,
               cutum::GuiKey::ModControl});
  input.OnKey({cutum::GuiKey::C, cutum::GuiKeyAction::Press,
               cutum::GuiKey::ModControl});
  Expect(clipboard.Text == std::string("!") + "\xD0\x9F",
         "Ctrl+A/C copies UTF-8 text to clipboard");
  input.SetText("");
  input.OnKey({cutum::GuiKey::V, cutum::GuiKeyAction::Press,
               cutum::GuiKey::ModControl});
  Expect(input.GetText() == std::string("!") + "\xD0\x9F",
         "Ctrl+V pastes UTF-8 text from clipboard");

  // Ctrl+Backspace deletes the last UTF-8 word cleanly.
  input.SetText(std::string("\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 ") +
                "\xD0\xBC\xD0\xB8\xD1\x80");
  input.OnKey({cutum::GuiKey::Backspace, cutum::GuiKeyAction::Press,
               cutum::GuiKey::ModControl});
  Expect(input.GetText() ==
             std::string("\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 "),
         "Ctrl+Backspace deletes trailing UTF-8 word");

  // Disabled input blocks edits.
  input.SetEnabled(false);
  Expect(!input.OnChar({'x'}), "disabled text input rejects character input");
}

void TestScrollViewScrollbarHitTestAndViewportWidth()
{
  const cutum::GuiTheme theme = cutum::DefaultGuiTheme();
  cutum::UGuiScrollView scroll(&theme);
  scroll.SetBounds({0, 0, 200, 100});
  scroll.SetScrollbarMode(cutum::GuiScrollbarMode::Auto);

  auto child = std::make_unique<cutum::UGuiPanel>(&theme);
  auto *childPtr = child.get();
  scroll.Content().AddChild(std::move(child));

  int observedVpWidth = 0;
  scroll.SetAfterScrollLayout(
      [&](cutum::UGuiScrollView &sv)
      {
        const cutum::GuiRect vp = sv.ViewportRect();
        observedVpWidth = vp.W;
        // Intentionally make child wider than viewport to test HitTest guard.
        childPtr->SetBounds({vp.X, vp.Y - sv.GetScrollY(), 200, 300});
      });

  scroll.LayoutContent(6, 4);
  Expect(scroll.MaxScrollY() == 200, "scroll content extent measured");
  Expect(observedVpWidth == 200 - theme.ScrollbarWidth,
         "second pass of LayoutContent subtracts scrollbar width");
  Expect(scroll.HitTest(195, 50) == &scroll,
         "scrollbar track remains hit-testable even if child overflows");
}

void TestDialogFrameSyncsTabsAndFiltersDisabledFocusables()
{
  const cutum::GuiTheme theme = cutum::DefaultGuiTheme();
  cutum::UGuiDialogFrame frame(&theme);
  frame.SetBounds({0, 0, 400, 300});
  auto *tabs = frame.CreateTabBar({"Tab0", "Tab1"}, {});
  auto &page0 = frame.AddScrollPage();
  auto &page1 = frame.AddScrollPage();
  page0.AddChild(std::make_unique<cutum::UGuiButton>(&theme, "P0"));
  page1.AddChild(std::make_unique<cutum::UGuiButton>(&theme, "P1"));

  auto disabledBtn = std::make_unique<cutum::UGuiButton>(&theme, "Disabled");
  disabledBtn->SetEnabled(false);
  auto *disabledPtr = disabledBtn.get();
  frame.AddFooterButton(std::move(disabledBtn));
  auto enabledBtn = std::make_unique<cutum::UGuiButton>(&theme, "Ok");
  auto *enabledPtr = enabledBtn.get();
  frame.AddFooterButton(std::move(enabledBtn));

  frame.SetActivePage(1);
  Expect(tabs->GetActiveTab() == 1,
         "SetActivePage synchronizes TabBar active tab");

  std::vector<cutum::UGuiWidget *> focusables;
  frame.CollectFocusables(focusables);
  bool hasTabBar = false;
  bool hasDisabled = false;
  bool hasEnabled = false;
  for (cutum::UGuiWidget *w : focusables)
  {
    if (w == tabs)
      hasTabBar = true;
    if (w == disabledPtr)
      hasDisabled = true;
    if (w == enabledPtr)
      hasEnabled = true;
  }
  Expect(hasTabBar, "DialogFrame CollectFocusables includes TabBar");
  Expect(!hasDisabled, "DialogFrame CollectFocusables skips disabled buttons");
  Expect(hasEnabled, "DialogFrame CollectFocusables includes enabled buttons");
}

void TestSliderKeyboardAndSliderFieldReset()
{
  const cutum::GuiTheme theme = cutum::DefaultGuiTheme();
  cutum::UGuiSlider slider(&theme);
  slider.SetRange(0.f, 10.f);
  slider.SetStep(1.f);
  slider.SetValue(5.f);
  int commits = 0;
  slider.SetOnCommit([&](float) { ++commits; });
  Expect(slider.CanFocus(), "slider is keyboard focusable");
  Expect(slider.OnKey({cutum::GuiKey::Right, cutum::GuiKeyAction::Press, 0}),
         "slider handles Right arrow");
  Expect(std::fabs(slider.GetValue() - 6.f) < 1e-4f && commits == 1,
         "Right arrow increments slider by step and commits");

  cutum::UGuiSliderField field(&theme, "Reset");
  field.Configure(0.f, 2.f, 0.05f, 2);
  field.SetDefault(1.0f);
  field.SetValue(1.5f);
  Expect(std::fabs(field.GetValue() - 1.5f) < 1e-4f, "SliderField holds value");
  auto *resetBtn =
      dynamic_cast<cutum::UGuiButton *>(field.GetChildren().at(2).get());
  Expect(resetBtn && resetBtn->IsEnabled() && resetBtn->Activate(),
         "Reset button activates when value differs from default");
  Expect(std::fabs(field.GetValue() - 1.0f) < 1e-4f && !resetBtn->IsEnabled(),
         "Reset button restores default and disables itself");
}

void TestGridLayoutSkipsHiddenRowsAndThrowFormCollapses()
{
  const cutum::GuiTheme theme = cutum::DefaultGuiTheme();
  cutum::UGuiButton a(&theme, "A");
  cutum::UGuiButton hidden(&theme, "Hidden");
  hidden.SetVisible(false);
  cutum::UGuiButton b(&theme, "B");

  cutum::GuiGridSpec spec;
  spec.columns = 1;
  spec.vGap = 10;
  spec.Padding = 0;
  const std::vector<cutum::GuiGridItem> items = {
      {&a, 0, 0, 1, 1, 30},
      {&hidden, 1, 0, 1, 1, 30},
      {&b, 2, 0, 1, 1, 30},
  };
  const int rowH = std::max(30, a.GetPreferredHeight());
  const int measured =
      cutum::UGuiLayout::GridMeasure({0, 0, 200, 1000}, spec, items);
  Expect(measured == rowH * 2 + 10,
         "hidden middle grid row does not add extra vGap");

  cutum::UGuiPanel panel(&theme);
  cutum::ThrowSettings ts;
  ts.preset = cutum::ThrowPreset::Free;
  cutum::UThrowSettingsForm form(&theme, ts);
  int relayouts = 0;
  form.SetOnLayoutChanged([&] { ++relayouts; });
  form.BuildInto(panel);
  const int freeH = form.MeasureHeight();
  Expect(freeH == form.RowHeight(),
         "ThrowSettingsForm collapses checkboxes for Free preset");

  auto *presetBtn =
      dynamic_cast<cutum::UGuiButton *>(panel.GetChildren().at(0).get());
  Expect(presetBtn != nullptr, "ThrowSettingsForm has preset button");
  presetBtn->Activate(); // Free -> Restricted
  Expect(form.MeasureHeight() == form.RowHeight(),
         "Restricted preset stays collapsed");
  presetBtn->Activate(); // Restricted -> Custom
  Expect(form.MeasureHeight() == form.RowHeight() * 10 + form.RowGap() * 9 &&
             relayouts == 2,
         "Custom preset expands all 9 category checkboxes with row gaps");
  form.Layout({0, 0, 400, form.MeasureHeight()});
  for (size_t i = 0; i + 1 < panel.GetChildren().size(); ++i)
  {
    const auto a = panel.GetChildren()[i]->GetBounds();
    const auto b = panel.GetChildren()[i + 1]->GetBounds();
    Expect(a.Y + a.H < b.Y,
           "ThrowSettingsForm controls have positive vertical separation");
  }
}

void TestInfoBadgeUsesSemiTransparentBackdropAndClampsBounds()
{
  const cutum::GuiTheme theme = cutum::DefaultGuiTheme();
  cutum::UGuiRenderer renderer;

  cutum::UGuiLabel versionBadge(&theme, "0.0.5-develop");
  versionBadge.SetInfoBadgeStyle(true, false);
  versionBadge.SetBounds({8, 688, 300, 24});
  versionBadge.Draw(renderer);
  Expect(cutum::gLastFilledColor.a > 0.1f && cutum::gLastFilledColor.a < 0.9f,
         "InfoBadge uses a semi-transparent backdrop");
  Expect(cutum::gLastTextColor == theme.TextPrimary,
         "InfoBadge draws primary light text over dark translucent backdrop");
  Expect(cutum::gLastFilledRect.X == 8 && cutum::gLastFilledRect.W <= 300,
         "Left-aligned InfoBadge pins to left edge within Bounds");

  cutum::UGuiLabel coordsBadge(&theme, "X 10000  Y 64  Z -10000");
  coordsBadge.SetInfoBadgeStyle(true, true);
  coordsBadge.SetBounds({100, 688, 80, 24});
  coordsBadge.Draw(renderer);
  Expect(cutum::gLastFilledRect.X == 100 && cutum::gLastFilledRect.W == 80,
         "Right-aligned InfoBadge clamps backdrop inside Bounds when narrow");

  cutum::UGuiLabel modeBadge(&theme, "Creative");
  modeBadge.SetDrawBackground(true);
  modeBadge.SetTextAlign(cutum::GuiTextAlign::Center);
  modeBadge.SetBounds({1144, 8, 128, 24});
  modeBadge.Draw(renderer);
  Expect(cutum::gLastCenteredRect.X == 1144 &&
             cutum::gLastCenteredRect.Y == 8 &&
             cutum::gLastCenteredRect.W == 128 &&
             cutum::gLastCenteredRect.H == 24,
         "Single-line centered label aligns vertically inside its full Bounds");
}

} // namespace

int main()
{
  TestUpdatePropagatesDtThroughPanelsAndScrollView();
  TestHitTestRespectsReverseOrderForEqualZ();
  TestInputRouterMouseLeaveAndHiddenFocus();
  TestButtonRequiresReleaseInsideBounds();
  TestTabBarLeftClickEdgeAndKeyboard();
  TestTextInputShiftDigitUtf8AndClipboard();
  TestScrollViewScrollbarHitTestAndViewportWidth();
  TestDialogFrameSyncsTabsAndFiltersDisabledFocusables();
  TestSliderKeyboardAndSliderFieldReset();
  TestGridLayoutSkipsHiddenRowsAndThrowFormCollapses();
  TestInfoBadgeUsesSemiTransparentBackdropAndClampsBounds();
  std::cout << kTestName << ": OK" << std::endl;
  return 0;
}
