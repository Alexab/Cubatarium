#include "Gui/Screens/HudOverlayExtras.h"

#include "App/Settings/UiSettings.h"
#include "Game/CommandSessionService.h"
#include "Game/WorldGameMode.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Interfaces/IUConsoleSession.h"
#include "World/Core/World.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

namespace cutum::HudOverlayExtras
{

namespace
{

std::string FormatKeyBadge(const std::string &keyName)
{
  if (keyName == "grave")
  {
    return "` / ~";
  }
  if (keyName.size() == 1)
  {
    const char upper =
        static_cast<char>(std::toupper(static_cast<unsigned char>(keyName[0])));
    return std::string(1, upper);
  }
  return keyName.empty() ? "?" : keyName;
}

glm::vec3 ColorForChatKind(ChatLineKind kind)
{
  switch (kind)
  {
  case ChatLineKind::PlayerChat:
    return {0.96f, 0.97f, 1.0f};
  case ChatLineKind::CommandEcho:
    return {0.72f, 0.78f, 0.88f};
  case ChatLineKind::CommandSuccess:
    return {0.65f, 0.95f, 0.70f};
  case ChatLineKind::CommandError:
    return {1.0f, 0.52f, 0.48f};
  case ChatLineKind::System:
  default:
    return {0.86f, 0.90f, 0.96f};
  }
}

struct HelpRow
{
  std::string Key;
  std::string Label;
};

struct HelpSection
{
  std::string Title;
  std::vector<HelpRow> Rows;
};

} // namespace

void RenderHudChatFeed(UGuiContext &gui, const IUConsoleSession *session,
                       int width, int height, int insetL, int insetB,
                       int bottomAnchorY)
{
  if (!session || width <= 0 || height <= 0)
  {
    return;
  }
  const auto &log = session->GetChatLog();
  const ChatEntryMeta *meta = session->GetChatMeta();
  const size_t metaCount = session->GetChatMetaCount();
  if (log.empty() || !meta || metaCount < log.size())
  {
    return;
  }

  constexpr double kVisibleSeconds = 8.0;
  constexpr double kFadeSeconds = 2.0;
  constexpr size_t kMaxVisibleLines = 8;
  const double now = UCommandSessionService::SteadyNowSeconds();

  struct VisibleLine
  {
    size_t Index;
    float Alpha;
    ChatLineKind Kind;
  };
  std::array<VisibleLine, kMaxVisibleLines> visible{};
  size_t count = 0;

  for (size_t i = log.size(); i > 0 && count < kMaxVisibleLines; --i)
  {
    const size_t idx = i - 1;
    const double age = now - meta[idx].TimestampSec;
    if (age < 0.0 || age >= kVisibleSeconds + kFadeSeconds)
    {
      continue;
    }
    const float alpha =
        age <= kVisibleSeconds
            ? 1.0f
            : static_cast<float>(
                  std::clamp(1.0 - (age - kVisibleSeconds) / kFadeSeconds, 0.0,
                             1.0));
    if (alpha <= 0.02f)
    {
      continue;
    }
    visible[count++] = {idx, alpha, meta[idx].Kind};
  }
  if (count == 0)
  {
    return;
  }

  auto &renderer = gui.GetRenderer();
  const GuiTheme &theme = gui.GetTheme();
  const int pad = std::max(4, theme.Padding / 2);
  const int lineH = theme.FontSizeBody + pad;
  const int x = insetL + theme.Padding;
  const int maxWidth = std::min(width - x * 2, std::max(360, width * 46 / 100));
  // Anchor above bottom-left version info + hotbar margin + optional HUD dock.
  int bottomY = height - insetB - theme.HotbarSlotSize -
                std::max(theme.HotbarMarginBottom, theme.FontSizeBody + pad * 4) -
                lineH;
  bottomY = std::min(bottomY, height - insetB - lineH * 3);
  if (bottomAnchorY > 0)
  {
    bottomY = std::min(bottomY, bottomAnchorY);
  }

  renderer.BeginFrame(width, height);
  for (size_t n = 0; n < count; ++n)
  {
    const auto &entry = visible[n];
    const int y = bottomY - static_cast<int>(n) * (lineH + 2);
    if (y < theme.Padding * 4)
    {
      break;
    }
    const std::string &text = log[entry.Index];
    const int textW =
        std::min(maxWidth - pad * 2, renderer.MeasureTextWidth(text));
    const int boxW = std::min(maxWidth, textW + pad * 2);
    renderer.DrawFilledRect({x, y, boxW, lineH},
                            glm::vec4(0.04f, 0.05f, 0.08f, 0.48f * entry.Alpha));
    renderer.PushClipRect({x + pad, y, std::max(1, maxWidth - pad * 2), lineH});
    const glm::vec3 rgb = ColorForChatKind(entry.Kind);
    renderer.DrawTextAlpha(text, x + pad, y + pad / 2,
                           glm::vec4(rgb, entry.Alpha));
    renderer.PopClipRect();
  }
  renderer.EndFrame();
}

void RenderFpsCounter(UGuiContext &gui, const UWorld *world, int width,
                      int height, int insetR, int insetT)
{
  if (!world || width <= 0 || height <= 0)
  {
    return;
  }
  const double rawDt = world->GetWallFrameDelta();
  static const UWorld *lastWorld = nullptr;
  static double smoothDt = 0.0;
  if (world != lastWorld)
  {
    lastWorld = world;
    smoothDt = 0.0;
  }
  if (std::isfinite(rawDt) && rawDt > 0.0002 && rawDt < 2.0)
  {
    if (smoothDt <= 0.0)
    {
      smoothDt = rawDt;
    }
    else
    {
      const double alpha = std::clamp(rawDt * 4.0, 0.05, 0.5);
      smoothDt += (rawDt - smoothDt) * alpha;
    }
  }
  const int fps =
      smoothDt > 0.0 ? std::max(0, static_cast<int>(std::lround(1.0 / smoothDt)))
                     : 0;
  const std::string text =
      fps > 0 ? ("FPS: " + std::to_string(fps)) : std::string("FPS: --");

  auto &renderer = gui.GetRenderer();
  const GuiTheme &theme = gui.GetTheme();
  const int pad = theme.Padding;
  const int line = theme.FontSizeBody + pad;
  const int gap = std::max(2, pad / 4);
  const int innerPad = std::max(4, pad / 2);

  const int textW = renderer.MeasureTextWidth(text);
  const int textH = std::max(theme.FontSizeBody, renderer.MeasureTextHeight(text));
  const int boxW = textW + innerPad * 2;
  const int boxH = textH + innerPad;
  const int x = std::max(pad, width - insetR - pad - boxW);
  const int y = insetT + pad + line + gap;

  renderer.BeginFrame(width, height);
  renderer.DrawFilledRect({x, y, boxW, boxH},
                          glm::vec4(0.04f, 0.05f, 0.08f, 0.55f));
  renderer.DrawTextAlpha(text, x + innerPad, y + (boxH - textH) / 2,
                         glm::vec4(0.95f, 0.97f, 1.0f, 0.92f));
  renderer.EndFrame();
}

void RenderBottomF1Hint(UGuiContext &gui, int width, int height, int insetB)
{
#if defined(__ANDROID__)
  (void)gui;
  (void)width;
  (void)height;
  (void)insetB;
  return;
#else
  if (width <= 0 || height <= 0)
  {
    return;
  }
  auto &renderer = gui.GetRenderer();
  const GuiTheme &theme = gui.GetTheme();
  const std::string text = gui.Tr("Press F1 for help");

  const float prevScale = renderer.GetTextScale();
  renderer.SetTextScale(prevScale * 0.85f);
  const int textW = renderer.MeasureTextWidth(text);
  const int textH = std::max(12, renderer.MeasureTextHeight(text));
  const int x = (width - textW) / 2;
  const int y = height - insetB - textH - std::max(4, theme.Padding / 2);

  renderer.BeginFrame(width, height);
  renderer.DrawTextAlpha(text, x + 1, y + 1, glm::vec4(0.0f, 0.0f, 0.0f, 0.38f));
  renderer.DrawTextAlpha(text, x, y, glm::vec4(0.95f, 0.96f, 1.0f, 0.54f));
  renderer.EndFrame();
  renderer.SetTextScale(prevScale);
#endif
}

void RenderControlsHelpOverlay(UGuiContext &gui, const UiSettings *ui,
                               const UWorld *world, int width, int height)
{
  if (width <= 0 || height <= 0)
  {
    return;
  }
  const UiSettings fallback;
  const UiSettings &settings = ui ? *ui : fallback;
  const bool creative = !world || world->GetGameMode() == WorldGameMode::Creative;
  const bool cubatariumScheme =
      settings.ControlScheme == ControlScheme::Cubatarium;

  const auto tr = [&gui](const char *key) -> std::string
  { return std::string(gui.Tr(key)); };

  std::vector<HelpSection> leftSections;
  {
    HelpSection move{tr("Movement"), {}};
    move.Rows.push_back({"WASD", tr("Move")});
    move.Rows.push_back({"Ctrl", tr("Sprint / Fast fly")});
    move.Rows.push_back({"Space", tr("Jump / Fly up")});
    move.Rows.push_back({"Shift", tr("Crouch / Fly down")});
    if (creative)
    {
      move.Rows.push_back({"2x Space", tr("Toggle flight (Creative)")});
    }
    move.Rows.push_back({"F5", tr("Camera view")});
    move.Rows.push_back({"Alt", tr("Free cursor")});
    leftSections.push_back(std::move(move));

    HelpSection actions{tr("Actions"), {}};
    if (cubatariumScheme)
    {
      actions.Rows.push_back({"Hold LMB", tr("Break / Attack")});
      actions.Rows.push_back({"Tap LMB", tr("Place / Use")});
    }
    else
    {
      actions.Rows.push_back({"LMB", tr("Break / Attack")});
      actions.Rows.push_back({"RMB", tr("Place / Use")});
    }
    actions.Rows.push_back({"MMB", tr("Pick block")});
    actions.Rows.push_back({FormatKeyBadge(settings.DropKey), tr("Drop one")});
    actions.Rows.push_back(
        {FormatKeyBadge(settings.GrabKey), tr("Grab / place")});
    actions.Rows.push_back(
        {FormatKeyBadge(settings.ThrowKey), tr("Windup / throw")});
    if (creative)
    {
      actions.Rows.push_back({"Delete", tr("Instant delete (Creative)")});
    }
    leftSections.push_back(std::move(actions));
  }

  std::vector<HelpSection> rightSections;
  {
    HelpSection inv{tr("Inventory & Screens"), {}};
    inv.Rows.push_back({"0-9 / Wheel", tr("Hotbar slot")});
    inv.Rows.push_back(
        {FormatKeyBadge(settings.InventoryKey), tr("Inventory")});
    inv.Rows.push_back({FormatKeyBadge(settings.CraftKey), tr("Recipe book")});
    inv.Rows.push_back(
        {FormatKeyBadge(settings.CharacterKey), tr("Character")});
    if (creative)
    {
      inv.Rows.push_back(
          {FormatKeyBadge(settings.PaletteKey), tr("Creative palette")});
    }
    rightSections.push_back(std::move(inv));

    HelpSection chat{tr("Chat & Commands"), {}};
    chat.Rows.push_back({FormatKeyBadge(settings.ChatKey), tr("Open chat")});
    chat.Rows.push_back({"/", tr("Enter command")});
    chat.Rows.push_back(
        {FormatKeyBadge(settings.ConsoleKey), tr("Open console")});
    chat.Rows.push_back({"Tab", tr("Autocomplete")});
    chat.Rows.push_back({"F1", tr("Toggle this help")});
    chat.Rows.push_back({"F9 / F10", tr("Legacy HUD / Debug")});
    chat.Rows.push_back({"F11", tr("Toggle crosshair")});
    chat.Rows.push_back({"Esc", tr("Pause / Close overlay")});
    rightSections.push_back(std::move(chat));
  }

  auto &renderer = gui.GetRenderer();
  const GuiTheme &theme = gui.GetTheme();
  const int pad = std::max(10, theme.Padding);
  const int rowH = std::max(22, theme.FontSizeBody + std::max(8, theme.Padding));
  const int sectionGap = std::max(10, pad);
  const int titleH = rowH + pad;
  const int footerH = rowH + pad / 2;

  auto columnHeight = [&](const std::vector<HelpSection> &secs)
  {
    int h = 0;
    for (size_t i = 0; i < secs.size(); ++i)
    {
      if (i > 0)
        h += sectionGap;
      h += rowH + 4; // section heading
      h += static_cast<int>(secs[i].Rows.size()) * rowH;
    }
    return h;
  };

  const int contentH =
      std::max(columnHeight(leftSections), columnHeight(rightSections));
  const int cardW = std::min(width - pad * 2, std::max(560, theme.FontSizeBody * 44));
  const int cardH = std::min(height - pad * 2, titleH + contentH + footerH + pad * 2);
  const int cardX = (width - cardW) / 2;
  const int cardY = (height - cardH) / 2;
  const int colGap = pad * 2;
  const int colW = std::max(180, (cardW - pad * 2 - colGap) / 2);
  const int keyColW = std::max(96, colW * 38 / 100);

  renderer.BeginFrame(width, height);
  renderer.DrawFilledRect({cardX, cardY, cardW, cardH},
                          glm::vec4(0.05f, 0.06f, 0.09f, 0.82f));
  renderer.DrawBorderRect({cardX, cardY, cardW, cardH},
                          glm::vec4(0.50f, 0.58f, 0.72f, 0.55f), 1);

  const std::string title =
      tr("Controls Help") + " — " +
      (creative ? tr("Creative") : tr("Survival"));
  const int titleW = renderer.MeasureTextWidth(title);
  renderer.DrawTextAlpha(title, cardX + (cardW - titleW) / 2, cardY + pad,
                         glm::vec4(0.96f, 0.98f, 1.0f, 0.96f));
  renderer.DrawFilledRect({cardX + pad, cardY + pad + rowH + 2,
                           cardW - pad * 2, 1},
                          glm::vec4(0.50f, 0.58f, 0.72f, 0.35f));

  auto drawColumn = [&](const std::vector<HelpSection> &secs, int colX)
  {
    int y = cardY + pad + titleH;
    for (size_t s = 0; s < secs.size(); ++s)
    {
      if (s > 0)
        y += sectionGap;
      renderer.DrawTextAlpha(secs[s].Title, colX, y,
                             glm::vec4(0.65f, 0.82f, 1.0f, 0.95f));
      y += rowH + 4;
      for (const auto &row : secs[s].Rows)
      {
        if (y + rowH > cardY + cardH - footerH)
          break;
        const int badgeH = rowH - 4;
        const int textH = std::max(theme.FontSizeBody, renderer.MeasureTextHeight());
        const int textOffsetY = std::max(0, (badgeH - textH) / 2);
        renderer.DrawFilledRect({colX, y, keyColW - 8, badgeH},
                                glm::vec4(0.14f, 0.17f, 0.23f, 0.72f));
        renderer.DrawTextAlpha(row.Key, colX + 6, y + textOffsetY,
                               glm::vec4(1.0f, 0.93f, 0.70f, 0.95f));
        renderer.DrawTextAlpha(row.Label, colX + keyColW, y + textOffsetY,
                               glm::vec4(0.90f, 0.93f, 0.97f, 0.92f));
        y += rowH;
      }
    }
  };

  drawColumn(leftSections, cardX + pad);
  drawColumn(rightSections, cardX + pad + colW + colGap);

  const std::string footer = tr("Press F1 or Esc to close");
  const int footerW = renderer.MeasureTextWidth(footer);
  renderer.DrawTextAlpha(footer, cardX + (cardW - footerW) / 2,
                         cardY + cardH - footerH + 4,
                         glm::vec4(0.75f, 0.80f, 0.88f, 0.78f));
  renderer.EndFrame();
}

} // namespace cutum::HudOverlayExtras
