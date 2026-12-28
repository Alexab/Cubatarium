#ifndef WINDOW_MANAGER_NATIVE_QA_H
#define WINDOW_MANAGER_NATIVE_QA_H

#include <cstdint>
#include <memory>
#include <optional>

struct GLFWwindow;

namespace cutum
{

class UWorld;
struct ItemSurfaceFieldObservation;
struct LightPublicationObservation;

namespace native_qa
{

class UWindowManagerNativeQaSession
{
public:
  UWindowManagerNativeQaSession(UWorld *world,
                                const ItemSurfaceFieldObservation *itemField);
  ~UWindowManagerNativeQaSession();

  UWindowManagerNativeQaSession(const UWindowManagerNativeQaSession &) = delete;
  UWindowManagerNativeQaSession &
  operator=(const UWindowManagerNativeQaSession &) = delete;

  LightPublicationObservation *GetLightPublicationObserver() noexcept;
  void BeginFrame(UWorld *world, uint64_t renderedFrameSequence);
  void PrepareRender(GLFWwindow *window, UWorld &world,
                     ItemSurfaceFieldObservation &itemField,
                     std::optional<unsigned> pendingDiagnosticCapture,
                     unsigned diagnosticCapturesQueued,
                     uint64_t nextFrameSequence);
  void AfterRender();
  void FinishFrame(UWorld *world, uint64_t renderedFrameSequence);
  void DisarmFrame();
  void Finalize();

private:
  struct Impl;
  std::unique_ptr<Impl> State;
};

} // namespace native_qa
} // namespace cutum

#endif
