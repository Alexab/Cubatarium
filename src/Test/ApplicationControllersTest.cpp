#include "App/InventoryDragController.h"
#include "App/OverlayManager.h"
#include "Game/GameSession.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Interfaces/IUGuiIconSource.h"
#include "Gui/Screens/InGameHudScreen.h"

#include <iostream>
#include <memory>

namespace
{

using cutum::HotbarSlotView;
using cutum::InventoryEntryKind;
using cutum::InventoryEntryRef;
using cutum::IUGuiIconSource;
using cutum::OverlayEscapeResult;
using cutum::OverlayId;
using cutum::OverlayPointerCapture;
using cutum::SlotAddress;
using cutum::SlotSurface;
using cutum::UGameSession;
using cutum::UGuiContext;
using cutum::UInGameHudScreen;
using cutum::UInventoryDragController;
using cutum::UOverlayManager;

int Failures = 0;

void Check(bool condition, const char *message)
{
  if (!condition)
  {
    std::cerr << "FAIL: " << message << "\n";
    ++Failures;
  }
}

void TestOverlayManagerStateAndEscape()
{
  UOverlayManager mgr;
  Check(!mgr.IsAnyOpen(), "initial overlay manager has no open overlays");
  Check(!mgr.HasAnyCapture(), "initial overlay manager has no pointer capture");

  const OverlayEscapeResult idleEsc = mgr.HandleEscapeKey();
  Check(!idleEsc.Handled && idleEsc.OpenMainMenu,
        "Escape with no overlays requests main menu");

  mgr.SetOpen(OverlayId::Console, true);
  mgr.SetOpen(OverlayId::Palette, true);
  Check(mgr.IsAnyOpen(), "IsAnyOpen true when overlays are open");

  // Console has higher Escape priority than Palette.
  const OverlayEscapeResult esc1 = mgr.HandleEscapeKey();
  Check(esc1.Handled && esc1.ClearGameplayKeys && esc1.ClearGuiInput &&
            esc1.SyncCursor && !esc1.OpenMainMenu,
        "Escape closes Console first and requests keyboard/GUI/cursor sync");
  Check(!mgr.IsOpen(OverlayId::Console) && mgr.IsOpen(OverlayId::Palette),
        "Console closed while Palette remains open");

  const OverlayEscapeResult esc2 = mgr.HandleEscapeKey();
  Check(esc2.Handled && !esc2.ClearGameplayKeys && esc2.ClearGuiInput &&
            esc2.SyncCursor && !mgr.IsOpen(OverlayId::Palette),
        "Second Escape closes Palette");

  mgr.SetOpen(OverlayId::WorldGen, true);
  mgr.SetOpen(OverlayId::CharacterSheet, true);
  mgr.SetOpen(OverlayId::Crafting, true);
  mgr.SetOpen(OverlayId::Anvil, true);

  Check(mgr.HandleEscapeKey().Handled && !mgr.IsOpen(OverlayId::WorldGen),
        "Escape closes WorldGen before CharacterSheet");
  Check(mgr.HandleEscapeKey().Handled && !mgr.IsOpen(OverlayId::CharacterSheet),
        "Escape closes CharacterSheet before Crafting");
  Check(mgr.HandleEscapeKey().Handled && !mgr.IsOpen(OverlayId::Crafting),
        "Escape closes Crafting before Anvil");
  Check(mgr.HandleEscapeKey().Handled && !mgr.IsOpen(OverlayId::Anvil),
        "Escape closes Anvil");
  Check(!mgr.IsAnyOpen(), "All overlays closed after Escape cascade");

  // Pointer normalization and capture cancellation.
  Check(mgr.NormalizePointer(-5) == 0, "negative pointer clamps to 0");
  Check(mgr.NormalizePointer(999) == UOverlayManager::kMaxOverlayPointers - 1,
        "large pointer clamps to max - 1");
  mgr.SetCapture(0, OverlayPointerCapture::Crafting);
  mgr.SetCapture(1, OverlayPointerCapture::Anvil);
  Check(mgr.HasAnyCapture(), "HasAnyCapture reflects active captures");
  mgr.CancelCapture(OverlayPointerCapture::Crafting);
  Check(mgr.GetCapture(0) == OverlayPointerCapture::None &&
            mgr.GetCapture(1) == OverlayPointerCapture::Anvil,
        "CancelCapture only clears matching capture kind");
  mgr.ClearAllCapturesAndPressed();
  Check(!mgr.HasAnyCapture(), "ClearAllCapturesAndPressed clears all captures");

  // Probe snapshot round-trip.
  mgr.SetOpen(OverlayId::Console, true);
  mgr.SetOpen(OverlayId::Palette, false);
  mgr.SetSuppressConsoleToggleChar(true);
  const auto snap = mgr.CaptureProbeSnapshot();
  mgr.CloseWorldMenuOverlays();
  Check(!mgr.IsOpen(OverlayId::Console) && !mgr.IsSuppressConsoleToggleChar(),
        "CloseWorldMenuOverlays clears console and toggle suppression");
  mgr.RestoreProbeSnapshot(snap);
  Check(mgr.IsOpen(OverlayId::Console) && !mgr.IsOpen(OverlayId::Palette) &&
            mgr.IsSuppressConsoleToggleChar(),
        "RestoreProbeSnapshot restores saved overlay flags");

  // ControlsHelp (F1) toggle and Escape dismissal before Pause Menu.
  mgr.CloseWorldMenuOverlays();
  mgr.ToggleControlsHelp();
  Check(mgr.IsControlsHelpVisible(), "ControlsHelp opens cleanly");
  const OverlayEscapeResult helpEsc = mgr.HandleEscapeKey();
  Check(helpEsc.Handled && !helpEsc.OpenMainMenu &&
            !mgr.IsControlsHelpVisible(),
        "Escape dismisses F1 ControlsHelp before opening Pause Menu");

  // DeathSpectating flag round-trip (non-hardcore Escape restoration happens in
  // InputRouter where World->IsHardcoreDead() is known).
  mgr.SetDeathSpectating(true);
  Check(mgr.IsDeathSpectating(), "SetDeathSpectating sets spectate flag");
  mgr.SetDeathSpectating(false);
  Check(!mgr.IsDeathSpectating(), "SetDeathSpectating clears spectate flag");
  mgr.SetDeathOverlayVisible(false);
}

void TestInventoryDragControllerHeadless()
{
  UInventoryDragController drag;
  drag.SetCursorPosition(320, 240);
  Check(drag.GetCursorX() == 320 && drag.GetCursorY() == 240,
        "drag controller tracks cursor coordinates");

  UOverlayManager emptyOverlays;
  SlotAddress out;
  Check(!drag.ResolveSlotAt(320, 240, out, emptyOverlays, nullptr, nullptr),
        "ResolveSlotAt returns false with no active screens");
}

void TestInGameHudScreenCaching()
{
  struct FakeSession : UGameSession
  {
    FakeSession() : UGameSession(nullptr, {}) {}
    size_t Bars{1};
    size_t Signature{100};
    size_t Selected{0};
    mutable size_t GetBarSlotsCalls{0};
    size_t GetBarCount() const override { return Bars; }
    size_t GetInventorySignature() const override { return Signature; }
    size_t GetSelectedSlot(size_t) const override { return Selected; }
    std::array<HotbarSlotView, 10> GetBarSlots(size_t bar) const override
    {
      ++GetBarSlotsCalls;
      std::array<HotbarSlotView, 10> result{};
      if (bar == 0)
      {
        result[0].Id = "stone";
        result[0].label = "Stone";
        result[0].CountLabel = "64";
        result[0].selected = (Selected == 0);
        result[0].Entry.empty = false;
        result[0].Entry.kind = InventoryEntryKind::Block;
        result[0].Entry.Id = "stone";
        result[0].Entry.count = 64;
      }
      return result;
    }
  } session;

  struct FakeIcons : IUGuiIconSource
  {
    GLuint NextTex{1};
    mutable size_t Lookups{0};
    GLuint GetBlockIconTexture(const std::string &) override
    {
      ++Lookups;
      return NextTex;
    }
    GLuint GetObjectIconTexture(const std::string &) override
    {
      ++Lookups;
      return NextTex;
    }
    GLuint GetObjectIconTextureIfCached(const std::string &) const override
    {
      return NextTex;
    }
    GLuint GetCreatureIconTexture(const std::string &) override
    {
      ++Lookups;
      return NextTex;
    }
    GLuint GetSkinIconTexture(const std::string &) override
    {
      ++Lookups;
      return NextTex;
    }
    GLuint GetItemIconTexture(const std::string &) override
    {
      ++Lookups;
      return NextTex;
    }
    void WarmupItemIcons(size_t) override {}
    size_t PendingItemIcons() const override { return 0; }
    GLuint GetBlockIconTextureIfCached(const std::string &) const override
    {
      return NextTex;
    }
    void QueueBlockIcon(const std::string &) override {}
    void WarmupBlockIcons(size_t) override {}
    size_t PendingBlockIcons() const override { return 0; }
  } icons;

  UGuiContext ctx;
  UInGameHudScreen hud(&session, &ctx.GetTheme(), &icons);
  hud.OnAttach(ctx);
  hud.Build(ctx);
  hud.OnViewportChanged(1280, 720);

  // Frame 1: builds widgets, runs layout once, syncs slots and icons once.
  hud.Update(0.016);
  hud.SyncSlotIcons();
  const size_t layoutAfter1 = hud.GetLayoutPassCountForTest();
  const size_t slotSyncAfter1 = hud.GetSlotSyncPassCountForTest();
  const size_t iconSyncAfter1 = hud.GetIconSyncPassCountForTest();
  const size_t barCallsAfter1 = session.GetBarSlotsCalls;
  const size_t iconLookupsAfter1 = icons.Lookups;
  Check(layoutAfter1 >= 1 && slotSyncAfter1 == 1 && iconSyncAfter1 == 1,
        "initial HUD frame performs layout, slot sync, and icon sync");

  // Frames 2..11: steady state — zero extra layout/slot/icon syncs!
  for (int i = 0; i < 10; ++i)
  {
    hud.OnViewportChanged(1280, 720);
    hud.Update(0.016);
    hud.SyncSlotIcons();
  }
  Check(hud.GetLayoutPassCountForTest() == layoutAfter1,
        "steady frames skip redundant HUD layout passes");
  Check(hud.GetSlotSyncPassCountForTest() == slotSyncAfter1,
        "steady frames skip redundant UpdateSlotData passes");
  Check(hud.GetIconSyncPassCountForTest() == iconSyncAfter1,
        "steady frames skip redundant SyncSlotIcons passes");
  Check(session.GetBarSlotsCalls == barCallsAfter1,
        "steady frames make zero GetBarSlots calls");
  Check(icons.Lookups == iconLookupsAfter1,
        "steady frames make zero icon texture lookups");

  // Inventory signature change triggers exactly 1 slot + icon sync, 0 layout.
  session.Signature = 200;
  hud.Update(0.016);
  hud.SyncSlotIcons();
  Check(hud.GetLayoutPassCountForTest() == layoutAfter1,
        "inventory change does not re-run layout");
  Check(hud.GetSlotSyncPassCountForTest() == slotSyncAfter1 + 1,
        "inventory change re-syncs slot data");
  Check(hud.GetIconSyncPassCountForTest() == iconSyncAfter1 + 1,
        "inventory change re-syncs slot icons");

  // Selection change also invalidates slot cache even if storage sig is same.
  session.Selected = 2;
  hud.Update(0.016);
  Check(hud.GetSlotSyncPassCountForTest() == slotSyncAfter1 + 2,
        "selection change invalidates slot cache");

  // Viewport resize triggers layout refresh.
  hud.OnViewportChanged(1920, 1080);
  hud.Update(0.016);
  Check(hud.GetLayoutPassCountForTest() > layoutAfter1,
        "viewport resize triggers HUD layout refresh");

  // InvalidateIconCache forces icon re-sync on next SyncSlotIcons.
  const size_t iconsBeforeInvalidate = hud.GetIconSyncPassCountForTest();
  hud.InvalidateIconCache();
  hud.SyncSlotIcons();
  Check(hud.GetIconSyncPassCountForTest() == iconsBeforeInvalidate + 1,
        "InvalidateIconCache forces icon refresh");

  // Missing icon (texture 0) retries on subsequent SyncSlotIcons until ready.
  icons.NextTex = 0;
  session.Signature = 300;
  hud.SyncSlotIcons();
  const size_t afterMissing = hud.GetIconSyncPassCountForTest();
  icons.NextTex = 7;
  hud.SyncSlotIcons();
  Check(hud.GetIconSyncPassCountForTest() == afterMissing + 1,
        "missing icon retries on next SyncSlotIcons");
  hud.SyncSlotIcons();
  Check(hud.GetIconSyncPassCountForTest() == afterMissing + 1,
        "once icon resolves non-zero, steady SyncSlotIcons caches again");
}

} // namespace

int main()
{
  TestOverlayManagerStateAndEscape();
  TestInventoryDragControllerHeadless();
  TestInGameHudScreenCaching();

  if (Failures != 0)
  {
    std::cerr << "application_controllers_test: " << Failures
              << " failure(s)\n";
    return 1;
  }
  std::cout << "application_controllers_test: PASS\n";
  return 0;
}
