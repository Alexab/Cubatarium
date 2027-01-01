#ifndef HUD_OVERLAY_EXTRAS_H
#define HUD_OVERLAY_EXTRAS_H

namespace cutum
{

class UGuiContext;
class IUConsoleSession;
struct UiSettings;

namespace HudOverlayExtras
{

/// Renders fading recent chat/command lines in the bottom-left HUD area when
/// the console overlay is closed. Optional bottomAnchorY clamps the lowest
/// chat line above bottom-anchored HUD panels (vitals / carry hints).
void RenderHudChatFeed(UGuiContext &gui, const IUConsoleSession *session,
                       int width, int height, int insetL, int insetB,
                       int bottomAnchorY = -1);

/// Renders a compact FPS-only badge in the top-right HUD area (below the mode
/// badge) when ui.show_fps is enabled and the full debug overlay is off.
/// `worldToken` resets FPS smoothing whenever the active world changes.
void RenderFpsCounter(UGuiContext &gui, double wallFrameDelta,
                      const void *worldToken, int width, int height, int insetR,
                      int insetT);

/// Renders the semi-transparent bottom English hint "Press F1 for help"
/// (desktop only, hidden while F1 help / Console / Death / FlightSim active).
void RenderBottomF1Hint(UGuiContext &gui, int width, int height, int insetB);

/// Renders the translucent controls help card over the live world when toggled
/// with F1, dynamically reflecting configured bindings, control scheme & mode.
void RenderControlsHelpOverlay(UGuiContext &gui, const UiSettings *ui,
                               bool creativeMode, int width, int height);

} // namespace HudOverlayExtras

} // namespace cutum

#endif // HUD_OVERLAY_EXTRAS_H
