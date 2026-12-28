#ifndef WINDOW_FLIGHT_DIAGNOSTICS_H
#define WINDOW_FLIGHT_DIAGNOSTICS_H

#define GLFW_INCLUDE_NONE
#include "App/Platform/FlightCaptureReceipt.h"
#include "Gpu/GlIncludes.h"
#include <GLFW/glfw3.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glm/glm.hpp>
#include <memory>
#include <optional>

namespace cutum
{

class UWorld;
class UApplication;
class UFlightCaptureService;
class TerrainGpuBufferCensus;
struct FlightCaptureGpuCheckpoint;
struct FlightCaptureCpuStorage;
struct ItemSurfaceFieldObservation;
struct PngAllocationObserver;

namespace native_qa
{
class UWindowManagerNativeQaSession;
}
class ULightPublicationObservationScope;

class UWindowFlightDiagnostics
{
public:
  UWindowFlightDiagnostics();
  ~UWindowFlightDiagnostics();

  bool IsDiagnosticCaptureReady();
  bool RequestDiagnosticCapture(unsigned id);
  unsigned GetDiagnosticCapturesQueued() const
  {
    return DiagnosticCapturesQueued;
  }
  const std::optional<unsigned> &GetPendingDiagnosticCapture() const
  {
    return PendingDiagnosticCapture;
  }

  void InspectFlightCaptureGpuBuffers(TerrainGpuBufferCensus &out) const;
  void SetFlightCaptureMemoryProbe(PngAllocationObserver observer);
  FlightCaptureCpuStorage InspectFlightCaptureCpuStorage() const;
  bool QueueFlightCapture(
      GLFWwindow *window, const std::filesystem::path &path, uint32_t index,
      float cameraX, float cameraY, GLenum source,
      std::optional<FlightCaptureReceipt> receipt = std::nullopt);
  void StopFlightCapture(FlightCaptureGpuCheckpoint *checkpoint = nullptr);

private:
  friend class UWindowFlightSession;

  std::unique_ptr<UFlightCaptureService> FlightCapture;
  std::optional<unsigned> PendingDiagnosticCapture;
  unsigned DiagnosticCapturesQueued{0};
};

class UWindowFlightSession
{
public:
  UWindowFlightSession(UWindowFlightDiagnostics &diagnostics, UWorld *world,
                       FlightCaptureGpuCheckpoint *captureCheckpoint);
  ~UWindowFlightSession();

  UWindowFlightSession(const UWindowFlightSession &) = delete;
  UWindowFlightSession &operator=(const UWindowFlightSession &) = delete;

  void BeginFrame(UWorld *world);
  void RenderFrame(GLFWwindow *window, UWorld *world, UApplication *application,
                   const std::function<void()> &renderFn);
  void AfterRenderBeforeSwap(GLFWwindow *window, UWorld *world,
                             UApplication *application);
  void AfterSwap(GLFWwindow *window, UWorld *world);
  void Finalize();

private:
  void EmitRouteReportRow(GLFWwindow *window, UWorld *world);
  void TickTracesAndMeshAudit(UWorld *world, UApplication *application);
  void QueuePreSwapCaptures(GLFWwindow *window, UWorld *world,
                            UApplication *application);

  UWindowFlightDiagnostics &Diagnostics;
  FlightCaptureGpuCheckpoint *CaptureCheckpoint{nullptr};
  std::unique_ptr<ItemSurfaceFieldObservation> ItemField;
  std::unique_ptr<native_qa::UWindowManagerNativeQaSession> NativeQa;
  std::unique_ptr<ULightPublicationObservationScope> PublicationScope;
  std::unique_ptr<std::ofstream> FrameReport;
  uint64_t RenderedFrameSequence{0};
  uint64_t ReportFrames{0};
  glm::vec3 LastRouteEye{};
  unsigned StationaryFrames{0};
  bool ObserveRoute{false};
  bool CapturedLoadFailure{false};
  bool Finalized{false};

  bool CaptureFrontAfterSwap{false};
  std::filesystem::path FrontCapturePath;
  uint32_t FrontCaptureIndex{0};
  float FrontCaptureCameraX{0.0f};
  float FrontCaptureCameraY{0.0f};
};

} // namespace cutum

#endif // WINDOW_FLIGHT_DIAGNOSTICS_H
