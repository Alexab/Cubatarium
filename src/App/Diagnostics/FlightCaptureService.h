#ifndef FLIGHT_CAPTURE_SERVICE_H
#define FLIGHT_CAPTURE_SERVICE_H

#include "App/Platform/FlightCaptureGpuCheckpoint.h"
#include "App/Platform/FlightCaptureReceipt.h"
#include "Core/Memory/ScopedPngEncoder.h"
#include "Gpu/GlIncludes.h"
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

struct GLFWwindow;

namespace cutum
{

class TerrainGpuBufferCensus;

/// Opt-in evidence capture. GPU readback is pipelined through pixel-pack
/// buffers and PNG encoding/writes run off the render thread.
class UFlightCaptureService
{
public:
  explicit UFlightCaptureService(
      bool sampleCodec = false, PngAllocationObserver probe = {},
      std::chrono::milliseconds encoderDelay = std::chrono::milliseconds{0});
  ~UFlightCaptureService();

  UFlightCaptureService(const UFlightCaptureService &) = delete;
  UFlightCaptureService &operator=(const UFlightCaptureService &) = delete;

  FlightCaptureCpuStorage InspectCpuStorage();
  void InspectGpuBuffers(TerrainGpuBufferCensus &out) const;
  bool HasPendingGpuReadback() const;
  bool CanQueueCapture() const;
  void PollCompleted();
  bool QueueCapture(GLFWwindow *window, const std::filesystem::path &path,
                    uint32_t index, float camera_x, float camera_y,
                    GLenum source_buffer,
                    std::optional<FlightCaptureReceipt> receipt);
  void Shutdown();

private:
  struct Frame
  {
    int Width{};
    int Height{};
    std::filesystem::path Path;
    uint32_t Index{};
    float CameraX{};
    float CameraY{};
    GLenum SourceBuffer{GL_BACK};
    std::vector<unsigned char> Pixels;
    std::optional<FlightCaptureReceipt> Receipt;
    size_t PathBytes{};
  };

  struct PboSlot
  {
    GLuint Buffer{};
    GLsizeiptr StoreBytes{};
    GLsync Fence{};
    Frame Payload;
    bool Busy{};
  };

  static constexpr size_t KPboSlotCount = 3;
  static constexpr size_t KMaxQueuedImages = 4;
  size_t EncoderBackpressureCount{0};

  void ObserveCpuStorage();
  static void ObserveCodec(void *context, size_t live, size_t pending) noexcept;
  bool CopyPixels(PboSlot &slot);
  void ReleaseSlot(PboSlot &slot);
  bool QueueImage(PboSlot &slot, bool wait_for_space);
  void PollCompletedForShutdown();
  bool WriteOutput(const std::filesystem::path &path, const unsigned char *data,
                   size_t length, FlightCaptureOutput output,
                   size_t temporaryBytes);
  void WorkerLoop();

  std::array<PboSlot, KPboSlotCount> PboSlots{};
  mutable std::mutex Mutex;
  std::condition_variable WorkAvailable;
  std::condition_variable QueueSpaceAvailable;
  std::array<Frame, KMaxQueuedImages> ImageJobs{};
  size_t QueueHead{};
  FlightCaptureCpuStorage Cpu;
  bool StopWorker{};
  bool Stopped{};
  const bool SampleCodec;
  const PngAllocationObserver Probe;
  const std::chrono::milliseconds EncoderDelay;
  std::thread Worker;
};

} // namespace cutum

#endif
