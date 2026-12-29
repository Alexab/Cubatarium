#ifndef GUI_CONTEXT_H
#define GUI_CONTEXT_H

#include "App/Settings/UiSettings.h"
#include "Gui/Core/GuiMetrics.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Core/GuiTypes.h"
#include <functional>
#include <memory>
#include <vector>

namespace cutum
{

class IUGuiRenderer;
class UGuiRenderer;
class UGuiInputRouter;
class UGuiScreenBase;
class UGuiWidget;
class IUGuiClipboard;
class UShaderManager;
class UTextRenderer;

struct GuiContextStorage
{
  size_t context_bytes{}, renderer_bytes{}, router_bytes{};
  size_t listeners{}, listener_capacity{}, listener_bytes{}, focus_entries{}, focus_bytes{};
  size_t clip_bytes{}, vertex_bytes{};
  bool screen_attached{}, root_bound{}, renderer_bound{}, has_focus{};
  bool bindings_match{}, supported{};
};

class UGuiContext
{
public:
  using MetricsChangedFn = std::function<void(const GuiMetrics &)>;

  UGuiContext();
  ~UGuiContext();

  bool Initialize(std::shared_ptr<UShaderManager> shaderManager,
                  std::shared_ptr<UTextRenderer> textRenderer);
  bool InitializeWithExternalRenderer(IUGuiRenderer *renderer);
  void Shutdown();

  void SetScreen(std::unique_ptr<UGuiScreenBase> screen);
  UGuiScreenBase *GetScreen() { return ActiveScreen.get(); }
  const UGuiScreenBase *GetScreen() const { return ActiveScreen.get(); }
  // Inspect on the UI thread. The caller accounts for the owning context
  // allocation, the active screen subtree and shared rendering resources.
  GuiContextStorage InspectOwnedStorage() const noexcept;
  void InspectGpuBuffers(class TerrainGpuBufferCensus &out) const;

  void Update(double dt);
  void NotifyViewport(int WindowWidth, int WindowHeight, int insetLeft = 0,
                      int insetTop = 0, int insetRight = 0,
                      int insetBottom = 0);
  void Render(int WindowWidth, int WindowHeight, int insetLeft = 0,
              int insetTop = 0, int insetRight = 0, int insetBottom = 0);
  void RenderOverlay(UGuiWidget &root, int WindowWidth, int WindowHeight,
                     bool expandRootToViewport = true);
  void ClearFocusIfHidden();

  bool RouteKey(const GuiKeyEvent &event);
  bool RouteChar(const GuiCharEvent &event);
  bool RouteMouseDown(const GuiMouseEvent &event);
  bool RouteMouseUp(const GuiMouseEvent &event);
  bool RouteMouseMove(const GuiMouseEvent &event);
  bool RouteScroll(const GuiScrollEvent &event, int mouseX, int mouseY);

  bool WantsCaptureMouse() const;
  bool WantsCaptureKeyboard() const;
  void ClearInputState();

  IUGuiRenderer &GetRenderer() { return *ActiveRenderer(); }
  const IUGuiRenderer *GetRendererPtr() const noexcept
  {
    return ActiveRenderer();
  }
  const GuiTheme &GetTheme() const { return Theme; }
  const GuiMetrics &GetMetrics() const { return Metrics; }

  void SetClipboard(IUGuiClipboard *clipboard) { Clipboard = clipboard; }
  IUGuiClipboard *GetClipboard() const { return Clipboard; }

  bool SetLanguage(UiLanguage language);
  UiLanguage GetLanguage() const { return Language; }
  const char *Tr(const char *label) const;
  void ApplyUiScale(float scale);
  float GetUiScale() const { return UiScale; }

  void AddMetricsChangedListener(MetricsChangedFn listener);
  void ClearMetricsChangedListeners();

private:
  IUGuiRenderer *ActiveRenderer() const noexcept;
  void NotifyMetricsChanged();
  void UnbindScreenInput();
  void BindScreenInput();
  void RenderWidgetTree(UGuiWidget &root, int WindowWidth, int WindowHeight,
                        bool expandRootToViewport);

  GuiTheme BaseTheme;
  float UiScale{1.f};
  UiLanguage Language{UiLanguage::English};
  GuiMetrics Metrics;
  IUGuiClipboard *Clipboard{nullptr};
  GuiTheme Theme;
  std::unique_ptr<UGuiRenderer> Renderer;
  IUGuiRenderer *ExternalRenderer{nullptr};
  std::unique_ptr<UGuiInputRouter> InputRouter;
  std::unique_ptr<UGuiScreenBase> ActiveScreen;
  std::vector<MetricsChangedFn> MetricsListeners;
  int LastViewportW{0};
  int LastViewportH{0};
  int LastInsetLeft{0};
  int LastInsetTop{0};
  int LastInsetRight{0};
  int LastInsetBottom{0};
  bool HasViewportNotification{false};
};

} // namespace cutum

#endif
