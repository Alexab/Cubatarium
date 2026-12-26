#include <string_view>

#include "App/Diagnostics/DiagnosticCameraStep.h"
#include "App/Platform/WindowManager.h"
#include "App/Platform/FlightCaptureGpuCheckpoint.h"
#include "App/Platform/DesktopShutdownCheckpoint.h"
#include "Render/Engine/DynamicMeshStorage.h"
#include "App/Application.h"
#include "App/Core.h"
#include "App/SaveFailurePolicy.h"
#include "App/Platform/CursorCapture.h"
#include "App/Platform/InputManager.h"
#include "App/Platform/Log.h"
#include "App/Settings/AppState.h"
#include "Blocks/Input/BlockInputController.h"
#include "Core/FrameStageWatchdog.h"
#include "Core/Memory/NativeThreadStack.h"
#include "Core/Memory/ScopedPngEncoder.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Core/Progress/IUProgressSink.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Creatures/Visual/CreatureBonePaletteGpu.h"
#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Creatures/Diagnostics/CreaturePassTimingProbe.h"
#include "Creatures/Influence/InfluenceApplier.h"
#include "Creatures/Influence/InfluenceResolver.h"
#include "Creatures/Player/User.h"
#include "Game/CreatureVisualQaSpawner.h"
#include "Game/Inventory/InventoryTypes.h"
#include "Game/ModePolicy.h"
#include "Game/WorldGameMode.h"
#include "Gui/Core/GuiMetrics.h"
#include "Gui/Interfaces/IUInventoryViewModel.h"
#include "Items/ItemGltfTextureCache.h"
#include "Items/ItemSurfaceFieldObservation.h"
#include "Items/ItemSurfaceRenderer.h"
#include "Test/Native/ModernPendingMaterialCapture.h"
#include "Test/Native/SelectedLightRecovery.h"
#include "Test/Native/WestWetProgressReceipt.h"
#include "Render/Backend/RenderBackendCaps.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/WestTransparentContextGuard.h"
#include "Render/Engine/ViewEngine.h"
#include "Render/Gl/PersistentComputeStorage.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/Pipeline/GlStateMask.h"
#include "Render/Pipeline/GlStateScope.h"
#include "Render/Textures/TextureCube.h"
#include "ThirdParty/stb_image.h"
#include "World/Core/World.h"
#include "World/Diagnostics/FramePerfMonitor.h"
#include "World/Diagnostics/MeshAuditDiagnostics.h"
#include "World/Diagnostics/Profile.h"
#include "World/Lighting/LightUtil.h"
#include "World/Math/BlockTypes.h"
#include "World/Mesh/WorldMeshService.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <tuple>
#include <iomanip>
#include <iostream>
#include <limits>
#include <mutex>
#include <nlohmann/json.hpp>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace cutum
{

namespace
{

glm::ivec2 CursorToFramebufferPixels(GLFWwindow *window, float x, float y)
{
  if (!window)
  {
    return {static_cast<int>(x), static_cast<int>(y)};
  }
  int fb_w = 0;
  int fb_h = 0;
  int win_w = 0;
  int win_h = 0;
  glfwGetFramebufferSize(window, &fb_w, &fb_h);
  glfwGetWindowSize(window, &win_w, &win_h);
  if (win_w <= 0 || win_h <= 0 || fb_w <= 0 || fb_h <= 0)
  {
    return {static_cast<int>(x), static_cast<int>(y)};
  }
  const float sx = static_cast<float>(fb_w) / static_cast<float>(win_w);
  const float sy = static_cast<float>(fb_h) / static_cast<float>(win_h);
  return {static_cast<int>(x * sx), static_cast<int>(y * sy)};
}

void TrySetWindowIcon(GLFWwindow *window)
{
  if (!window)
  {
    return;
  }
  const char *paths[] = {"icon.png", "resources/branding/icon-64.png"};
  for (const char *path : paths)
  {
    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char *pixels = stbi_load(path, &width, &height, &channels, 4);
    if (!pixels || width <= 0 || height <= 0)
    {
      continue;
    }
    GLFWimage image{};
    image.width = width;
    image.height = height;
    image.pixels = pixels;
    glfwSetWindowIcon(window, 1, &image);
    stbi_image_free(pixels);
    return;
  }
}

float ReadFlightCaptureEnvFloat(const char *name, float fallback)
{
  const char *value = std::getenv(name);
  if (!value || value[0] == '\0')
  {
    return fallback;
  }
  char *end = nullptr;
  const float parsed = std::strtof(value, &end);
  if (end == value || *end != '\0' || !std::isfinite(parsed))
  {
    return fallback;
  }
  return parsed;
}

bool ReadFlightCaptureEnvBool(const char *name)
{
  const char *value = std::getenv(name);
  return value && value[0] == '1' && value[1] == '\0';
}

} // namespace

/// Opt-in evidence capture. GPU readback is pipelined through pixel-pack
/// buffers and PNG encoding/writes run off the render thread.
class UFlightCaptureService
{
public:
  explicit UFlightCaptureService(bool sampleCodec = false, PngAllocationObserver probe = {})
      : SampleCodec(sampleCodec), Probe(probe), Worker([this] { WorkerLoop(); }) {}

  ~UFlightCaptureService() { Shutdown(); }

  FlightCaptureCpuStorage InspectCpuStorage()
  {
    std::lock_guard lock(Mutex);
    auto snapshot = Cpu;
    snapshot.serviceInlineBytes = sizeof(*this);
    snapshot.slotLimit = KPboSlotCount;
    snapshot.queueLimit = KMaxQueuedImages;
    snapshot.codecSampled = SampleCodec;
    snapshot.pathBackingSupported = StlSourceStorage::SupportedProfile();
    snapshot.workerFrameInlineBytes = sizeof(Frame);
    snapshot.receiptInlineBytes = sizeof(FlightCaptureReceipt);
#ifdef _WIN32
    DWORD flags{};
    snapshot.workerHandleObserved = Worker.joinable() && GetHandleInformation(Worker.native_handle(), &flags) != 0;
#endif
    return snapshot;
  }

  void InspectGpuBuffers(TerrainGpuBufferCensus &out) const
  {
    for (const PboSlot &slot : PboSlots)
      out.Add(TerrainGpuBufferRole::WindowCapture, slot.Buffer);
  }

  bool HasPendingGpuReadback() const
  {
    return std::any_of(PboSlots.begin(), PboSlots.end(),
                       [](const PboSlot &slot) { return slot.Busy; });
  }

  bool CanQueueCapture() const
  {
    return std::any_of(PboSlots.begin(), PboSlots.end(),
                       [](const PboSlot &slot) { return !slot.Busy; });
  }

  void PollCompleted()
  {
    for (PboSlot &slot : PboSlots)
    {
      if (!slot.Busy || !slot.Fence)
      {
        continue;
      }

      const GLenum wait = glClientWaitSync(slot.Fence, 0, 0);
      if (wait == GL_TIMEOUT_EXPIRED)
      {
        continue;
      }
      if (wait == GL_WAIT_FAILED)
      {
        CubatariumLogInfo("FlightCapture",
                          "GPU readback fence failed index=" +
                              std::to_string(slot.Payload.Index));
        ReleaseSlot(slot);
        continue;
      }

      if (!CopyPixels(slot))
      {
        CubatariumLogInfo("FlightCapture", "GPU readback copy failed index=" +
                                            std::to_string(slot.Payload.Index));
        ReleaseSlot(slot);
        continue;
      }
      // A completed diagnostic frame remains owned by its bounded PBO slot
      // while the encoder is full. QueueImage does not move on rejection.
      // Releasing the slot first used to silently drop already-accepted PNGs.
      if (QueueImage(slot, false))
        ReleaseSlot(slot);
      else
      {
        ++EncoderBackpressureCount;
        if ((EncoderBackpressureCount & (EncoderBackpressureCount - 1)) == 0)
          CubatariumLogInfo("FlightCapture",
                            "encoder_backpressure retained=" +
                                std::to_string(EncoderBackpressureCount));
      }
    }
  }

  bool QueueCapture(GLFWwindow *window, const std::filesystem::path &path,
                    uint32_t index, float camera_x, float camera_y,
                    GLenum source_buffer,
                    std::optional<FlightCaptureReceipt> receipt)
  {
    if (!window)
    {
      return false;
    }

    PboSlot *slot = nullptr;
    for (PboSlot &candidate : PboSlots)
    {
      if (!candidate.Busy)
      {
        slot = &candidate;
        break;
      }
    }
    if (!slot)
    {
      return false;
    }

    int width = 0;
    int height = 0;
    glfwGetFramebufferSize(window, &width, &height);
    if (width <= 0 || height <= 0)
    {
      return false;
    }
    // Reserve room for the optional receipt before consuming a readback slot.
    const size_t suffix = receipt ? 5 : 0;
    if (path.empty() || path.native().size() > 32766 - suffix ||
        path.filename().native().size() > 255 - suffix || !RgbaPngRequestUpper(width, height))
      return false;
    const auto extentBytes = RgbaPngInputBytes(width, height);
    if (!extentBytes || extentBytes > static_cast<size_t>(std::numeric_limits<GLsizeiptr>::max()))
    {
      return false;
    }
    const auto byte_count = static_cast<GLsizeiptr>(extentBytes);
    Frame payload{width, height, path, index, camera_x, camera_y, source_buffer, {}, std::move(receipt)};
    StlSourceStorage pathStorage;
    pathStorage.Text(payload.Path.native());
    payload.PathBytes = pathStorage.bytes.requested;

    const PackCaptureScope pack(source_buffer);
    const bool cold = !slot->Buffer;
    if (cold)
      glGenBuffers(1, &slot->Buffer);
    if (!slot->Buffer)
      return false;
    glBindBuffer(GL_PIXEL_PACK_BUFFER, slot->Buffer);
    if (slot->StoreBytes != byte_count)
    {
      glBufferData(GL_PIXEL_PACK_BUFFER, byte_count, nullptr, GL_STREAM_READ);
      if (glGetError() != GL_NO_ERROR)
      {
        slot->StoreBytes = 0;
        if (cold)
        {
          glDeleteBuffers(1, &slot->Buffer);
          slot->Buffer = 0;
        }
        return false;
      }
      slot->StoreBytes = byte_count;
    }
    else if (glGetError() != GL_NO_ERROR)
      return false;
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    if (glGetError() != GL_NO_ERROR)
      return false;
    GLsync fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);

    if (!fence)
    {
      // The PBO contents cannot be reused safely without a completion fence.
      glFinish();
      CubatariumLogInfo("FlightCapture",
                        "Could not create GPU readback fence index=" +
                            std::to_string(index));
      return false;
    }

    slot->Payload = std::move(payload);
    slot->Fence = fence;
    slot->Busy = true;
    {
      std::lock_guard lock(Mutex);
      ++Cpu.acceptedFrames;
      ++Cpu.current.activeSlots;
      Cpu.current.slotPathBytes += slot->Payload.PathBytes;
      Cpu.current.slotReceipts += slot->Payload.Receipt.has_value();
      ObserveCpuStorage();
    }
    return true;
  }

  void Shutdown()
  {
    if (Stopped)
    {
      return;
    }

    if (HasPendingGpuReadback())
    {
      // Shutdown is the only place where we wait: retain queued evidence while
      // the GL context is still current, then drain image jobs before teardown.
      glFinish();
      PollCompletedForShutdown();
    }

    {
      std::lock_guard<std::mutex> lock(Mutex);
      StopWorker = true;
    }
    WorkAvailable.notify_all();
    if (Worker.joinable())
    {
      Worker.join();
    }

    for (PboSlot &slot : PboSlots)
    {
      ReleaseSlot(slot);
      if (slot.Buffer)
        glDeleteBuffers(1, &slot.Buffer);
      slot.Buffer = 0;
      slot.StoreBytes = 0;
    }
    Stopped = true;
  }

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

  struct PackCaptureScope
  {
    static constexpr std::array<GLenum, 4> Fields{
        GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS};
    std::array<GLint, Fields.size()> Previous{};
    GLint ReadFramebuffer{}, DefaultReadBuffer{}, PackBuffer{};

    explicit PackCaptureScope(GLenum source)
    {
      glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &ReadFramebuffer);
      glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &PackBuffer);
      glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
      glGetIntegerv(GL_READ_BUFFER, &DefaultReadBuffer);
      glReadBuffer(source);
      for (size_t i = 0; i < Fields.size(); ++i)
      {
        glGetIntegerv(Fields[i], &Previous[i]);
        glPixelStorei(Fields[i], i == 0 ? 1 : 0);
      }
    }
    ~PackCaptureScope()
    {
      for (size_t i = 0; i < Fields.size(); ++i)
        glPixelStorei(Fields[i], Previous[i]);
      glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(PackBuffer));
      glReadBuffer(static_cast<GLenum>(DefaultReadBuffer));
      glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(ReadFramebuffer));
    }
  };

  void ObserveCpuStorage()
  {
    const auto &s = Cpu.current;
    if (s.LiveBytes() > Cpu.atPeakLive.LiveBytes())
      Cpu.atPeakLive = s;
    if (s.AdmittedBytes() > Cpu.atPeakAdmission.AdmittedBytes())
      Cpu.atPeakAdmission = s;
    if (s.TrackedLiveBytes() > Cpu.atPeakTracked.TrackedLiveBytes())
      Cpu.atPeakTracked = s;
    Cpu.peakCodecLiveRequestBytes = std::max(Cpu.peakCodecLiveRequestBytes, s.codecLiveRequestBytes);
  }

  static void ObserveCodec(void *context, size_t live, size_t pending) noexcept
  {
    auto &service = *static_cast<UFlightCaptureService *>(context);
    {
      std::lock_guard lock(service.Mutex);
      service.Cpu.current.codecLiveRequestBytes = live;
      service.Cpu.current.codecPendingRequestBytes = pending;
      service.ObserveCpuStorage();
    }
    if (service.Probe.sample)
      service.Probe.sample(service.Probe.context, live, pending);
  }

  bool CopyPixels(PboSlot &slot)
  {
    if (!slot.Payload.Pixels.empty())
      return true;
    if (slot.StoreBytes <= 0)
      return false;
    auto &pixels = slot.Payload.Pixels;
    try
    {
      std::lock_guard lock(Mutex);
      pixels.resize(static_cast<size_t>(slot.StoreBytes));
      ++Cpu.current.copiedSlots;
      Cpu.current.slotPixelBytes += pixels.capacity();
      ObserveCpuStorage();
    }
    catch (const std::bad_alloc &)
    {
      return false;
    }
    GLint previous = 0;
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &previous);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, slot.Buffer);
    const void *mapped = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, slot.StoreBytes, GL_MAP_READ_BIT);
    bool copied = false;
    if (mapped)
    {
      std::memcpy(pixels.data(), mapped, pixels.size());
      copied = glUnmapBuffer(GL_PIXEL_PACK_BUFFER) == GL_TRUE;
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(previous));
    return copied;
  }

  void ReleaseSlot(PboSlot &slot)
  {
    if (slot.Fence)
    {
      glDeleteSync(slot.Fence);
      slot.Fence = nullptr;
    }
    {
      std::lock_guard lock(Mutex);
      if (const auto charge = slot.Payload.Pixels.capacity())
      {
        --Cpu.current.copiedSlots;
        Cpu.current.slotPixelBytes -= charge;
      }
      if (slot.Payload.Width)
      {
        --Cpu.current.activeSlots;
        Cpu.current.slotPathBytes -= slot.Payload.PathBytes;
        Cpu.current.slotReceipts -= slot.Payload.Receipt.has_value();
      }
      slot.Payload = Frame{};
    }
    slot.Busy = false;
  }

  bool QueueImage(PboSlot &slot, bool wait_for_space)
  {
    std::unique_lock<std::mutex> lock(Mutex);
    if (wait_for_space)
    {
      QueueSpaceAvailable.wait(
          lock,
          [this] { return Cpu.current.queuedFrames < KMaxQueuedImages || StopWorker; });
    }
    if (Cpu.current.queuedFrames >= KMaxQueuedImages || StopWorker)
    {
      return false;
    }
    const auto charge = slot.Payload.Pixels.capacity();
    const auto pathCharge = slot.Payload.PathBytes;
    const bool hasReceipt = slot.Payload.Receipt.has_value();
    ImageJobs[(QueueHead + Cpu.current.queuedFrames) % KMaxQueuedImages] = std::move(slot.Payload);
    slot.Payload = Frame{};
    --Cpu.current.copiedSlots;
    Cpu.current.slotPixelBytes -= charge;
    --Cpu.current.activeSlots;
    Cpu.current.slotPathBytes -= pathCharge;
    Cpu.current.slotReceipts -= hasReceipt;
    ++Cpu.current.queuedFrames;
    Cpu.current.queuedPixelBytes += charge;
    Cpu.current.queuedPathBytes += pathCharge;
    Cpu.current.queuedReceipts += hasReceipt;
    ObserveCpuStorage();
    lock.unlock();
    WorkAvailable.notify_one();
    return true;
  }

  void PollCompletedForShutdown()
  {
    for (PboSlot &slot : PboSlots)
    {
      if (!slot.Busy)
      {
        continue;
      }
      // glFinish above guarantees this zero-time query must already complete.
      const GLenum wait =
          slot.Fence ? glClientWaitSync(slot.Fence, 0, 0) : GL_WAIT_FAILED;
      if (wait == GL_WAIT_FAILED)
      {
        ReleaseSlot(slot);
        continue;
      }
      if (CopyPixels(slot))
      {
        if (!QueueImage(slot, true))
        {
          CubatariumLogInfo("FlightCapture",
                            "could not queue completed frame during shutdown");
        }
        ReleaseSlot(slot);
      }
      else
      {
        CubatariumLogInfo("FlightCapture",
                          "GPU readback map failed during shutdown index=" +
                              std::to_string(slot.Payload.Index));
        ReleaseSlot(slot);
      }
    }
  }

  bool WriteOutput(const std::filesystem::path &path, const unsigned char *data, size_t length,
                   FlightCaptureOutput output, size_t temporaryBytes)
  {
#ifdef _WIN32
    struct File
    {
      HANDLE handle;
      ~File()
      {
        if (handle != INVALID_HANDLE_VALUE)
          CloseHandle(handle);
      }
    } file{CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                       CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (file.handle == INVALID_HANDLE_VALUE)
    {
      std::lock_guard lock(Mutex);
      ++Cpu.openFailures;
      return false;
    }
    {
      std::lock_guard lock(Mutex);
      ++Cpu.opens;
      ++Cpu.current.liveOutputFiles;
      Cpu.peakOpenFiles = std::max(Cpu.peakOpenFiles, Cpu.current.liveOutputFiles);
      Cpu.current.writeTemporaryBytes = temporaryBytes;
      ObserveCpuStorage();
      if (SampleCodec)
      {
        auto &sample = Cpu.lastWrite[static_cast<size_t>(output)];
        DWORD flags{}, handles{};
        sample.capture = Cpu.current;
        sample.payloadBytes = length;
        sample.fileHandleObserved = GetHandleInformation(file.handle, &flags) != 0;
        sample.workerThreadId = GetCurrentThreadId();
        sample.workerStack = ReadCurrentNativeStack();
        sample.processHandlesObserved = GetProcessHandleCount(GetCurrentProcess(), &handles) != 0;
        sample.processHandles = handles;
        sample.process = ReadWindowsProcessMemory();
      }
    }
    size_t offset = 0;
    while (offset < length)
    {
      const auto request = static_cast<DWORD>(std::min<size_t>(length - offset, MAXDWORD));
      DWORD written{};
      if (!WriteFile(file.handle, data + offset, request, &written, nullptr) || !written)
        break;
      offset += written;
    }
    {
      std::lock_guard lock(Mutex);
      const bool closed = CloseHandle(file.handle) != 0;
      if (closed)
        file.handle = INVALID_HANDLE_VALUE;
      --Cpu.current.liveOutputFiles;
      Cpu.current.writeTemporaryBytes = 0;
      Cpu.closes += closed;
      Cpu.closeFailures += !closed;
      return offset == length && closed;
    }
#else
    (void)output;
    (void)temporaryBytes;
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file)
      return false;
    file.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(length));
    file.close();
    return !file.fail();
#endif
  }

  void WorkerLoop()
  {
    const NativeThreadStackOwner nativeStack(NativeThreadKind::FrameCapture);
    for (;;)
    {
      Frame frame;
      {
        std::unique_lock<std::mutex> lock(Mutex);
        WorkAvailable.wait(lock,
                           [this] { return StopWorker || Cpu.current.queuedFrames != 0; });
        if (Cpu.current.queuedFrames == 0 && StopWorker)
        {
          return;
        }
        frame = std::move(ImageJobs[QueueHead]);
        ImageJobs[QueueHead] = Frame{};
        QueueHead = (QueueHead + 1) % KMaxQueuedImages;
        --Cpu.current.queuedFrames;
        Cpu.current.queuedPixelBytes -= frame.Pixels.capacity();
        Cpu.current.encoderPixelBytes = frame.Pixels.capacity();
        Cpu.current.queuedPathBytes -= frame.PathBytes;
        Cpu.current.encoderPathBytes = frame.PathBytes;
        Cpu.current.queuedReceipts -= frame.Receipt.has_value();
        Cpu.current.encoderReceipt = frame.Receipt.has_value();
        ObserveCpuStorage();
      }
      QueueSpaceAvailable.notify_one();

      // Diagnostic-only saturation control. This delays the encoder worker,
      // never the render thread, to exercise bounded capture backpressure.
      static const auto encoder_delay =
          std::chrono::milliseconds(static_cast<int>(
              std::clamp(ReadFlightCaptureEnvFloat(
                             "CUBA_FLIGHT_CAPTURE_ENCODE_DELAY_MS", 0.0f),
                         0.0f, 10000.0f)));
      if (encoder_delay.count() > 0)
        std::this_thread::sleep_for(encoder_delay);
      bool saved = false;
      try
      {
        std::error_code ec;
        std::filesystem::create_directories(frame.Path.parent_path(), ec);
        struct Output
        {
          UFlightCaptureService &service;
          const Frame &frame;
          uint64_t checksum{14695981039346656037ull};
        } output{*this, frame};
        saved = !ec && EncodeRgbaPng({frame.Pixels.data(), frame.Pixels.size(), frame.Width,
                                      frame.Height, true}, &output,
            [](void *context, const unsigned char *png, size_t length, size_t) {
              auto &out = *static_cast<Output *>(context);
              if (!out.service.WriteOutput(out.frame.Path, png, length, FlightCaptureOutput::Png, 0))
                return false;
              if (out.frame.Receipt)
                for (size_t i = 0; i < length; ++i)
                {
                  out.checksum ^= png[i];
                  out.checksum *= 1099511628211ull;
                }
              return true;
            }, SampleCodec ? PngAllocationObserver{this, ObserveCodec} : PngAllocationObserver{});
        if (saved && frame.Receipt)
        {
          // Bind the completed encoder output to the immutable readback pose.
          const auto base = frame.Path.filename();
          const auto name = base.u8string();
          auto receiptPath = frame.Path;
          receiptPath += ".json";
          const auto text = EncodeFlightCaptureReceipt(*frame.Receipt, frame.Index, frame.Width,
              frame.Height, output.checksum, {reinterpret_cast<const char *>(name.data()), name.size()},
              frame.SourceBuffer == GL_FRONT);
          StlSourceStorage storage;
          storage.Text(base.native());
          storage.Text(name);
          storage.Text(receiptPath.native());
          storage.Text(text);
          saved = WriteOutput(receiptPath, reinterpret_cast<const unsigned char *>(text.data()),
                              text.size(), FlightCaptureOutput::Receipt, storage.bytes.requested);
        }
      }
      catch (...)
      {
        saved = false;
      }
      {
        std::lock_guard lock(Mutex);
        std::vector<unsigned char>().swap(frame.Pixels);
        Cpu.current.encoderPixelBytes = 0;
        Cpu.persistedFrames += saved;
      }
      {
        const auto path = frame.Path.u8string();
        CubatariumLogInfo(
            "FlightCapture",
            std::string(saved ? "saved" : "write failed") +
                " index=" + std::to_string(frame.Index) + " source=" +
                (frame.SourceBuffer == GL_FRONT ? "GL_FRONT" : "GL_BACK") +
                " camera_x=" + std::to_string(frame.CameraX) + " camera_y=" +
                std::to_string(frame.CameraY) + " path=" + std::string(path.begin(), path.end()));
      }
      {
        std::lock_guard lock(Mutex);
        frame = Frame{};
        Cpu.current.encoderPathBytes = 0;
        Cpu.current.encoderReceipt = 0;
      }
    }
  }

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
  std::thread Worker;
};

UWindowManager::UWindowManager()
    : Window(nullptr), WindowWidth(1280), WindowHeight(720), IsRunning(false),
      IsInitialized(false), DeltaTime(0.0), SkyColor(0.5f, 0.7f, 1.0f, 1.0f),
      UseGradientSky(true),
      BlockInput(std::make_unique<UBlockInputController>())
{
  LastFrameTime = std::chrono::high_resolution_clock::now();
  LastAutosaveTime = std::chrono::steady_clock::now();
}

UWindowManager::~UWindowManager() { Shutdown(); }

bool UWindowManager::Initialize(int width, int height, const char *title,
                                bool visible)
{
  glfwSetErrorCallback(ErrorCallback);

  if (!glfwInit())
  {
    CubatariumLogError("Window", "Failed to initialize GLFW");
    return false;
  }

  const char *writer_path = std::getenv("CUBA_FLIGHT_QA_RECORD_WRITERS");
  const char *writer_case = std::getenv("CUBA_FLIGHT_QA_RECORD_WRITER_CASE");
  const bool coordinator_gpu_qa = writer_path && *writer_path && writer_case &&
      std::string(writer_case) == "coordinator-O37";

  auto createWindow = [&](int major, bool multisample) -> GLFWwindow *
  {
    glfwDefaultWindowHints();
    glfwWindowHint(GLFW_VISIBLE, visible ? GLFW_TRUE : GLFW_FALSE);
    // Windows clamps decorated windows to the session desktop, even when
    // hidden. Both flight sizes need the requested framebuffer for comparisons.
    if (!visible && title && std::string_view(title) == "flight-sim")
    {
      glfwWindowHint(GLFW_DECORATED, GLFW_FALSE);
      glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
    }
    if (visible)
    {
      glfwWindowHint(GLFW_FOCUS_ON_SHOW, GLFW_TRUE);
    }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, major);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    if (multisample)
    {
      glfwWindowHint(GLFW_SAMPLES, 4);
    }
    else
    {
      glfwWindowHint(GLFW_SAMPLES, 0);
    }
#ifdef __APPLE__
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#endif
    return glfwCreateWindow(width, height, title, nullptr, nullptr);
  };

  // Prefer no MSAA: Wall≪Sim cases are often GPU/present bound; 4x MSAA
  // inflates fragment cost. Config msaa_samples>0 can request MSAA later only
  // at recreate (not supported yet) — create without MSAA by default.
  // Ask for the version used by the desktop compute programs. A 3.3
  // request can return exactly 3.3 even on a modern graphics driver.
  Window = createWindow(4, false);
  if (!Window)
    Window = createWindow(4, true);
  if (!Window && !coordinator_gpu_qa)
  {
    CubatariumLogInfo("Window", "OpenGL 4.3 unavailable, retrying with 3.3 Core");
    Window = createWindow(3, false);
    if (!Window)
      Window = createWindow(3, true);
  }
  if (!Window)
  {
    CubatariumLogError(
        "Window",
        coordinator_gpu_qa ? "Failed to create required QA OpenGL 4.3 Core window." :
        "Failed to create OpenGL 3.3 window. Install or update your GPU "
        "driver (OpenGL 3.3 Core required).");
    glfwTerminate();
    return false;
  }

  TrySetWindowIcon(Window);

  WindowWidth = width;
  WindowHeight = height;

  // OpenGL context creation
  glfwMakeContextCurrent(Window);

  // Default uncapped present; ApplyPresentSettings after config load may
  // enable VSync.
  glfwSwapInterval(0);
  CubatariumLogInfo("Window", "SwapInterval set to 0 (vsync off)");

  // GLEW initialization (must be after context creation)
#ifndef __ANDROID__
  if (glewInit() != GLEW_OK)
  {
    CubatariumLogError("Window", "Failed to initialize GLEW");
    const auto retired_transparent_context=reinterpret_cast<uintptr_t>(Window);
    glfwDestroyWindow(Window);
    west_transparent_guard::ContextDestroyed(retired_transparent_context);
    Window = nullptr;
    glfwTerminate();
    return false;
  }
  RefreshRenderBackendCapsFromGl();
#endif

  west_transparent_guard::ContextCreated(reinterpret_cast<uintptr_t>(Window));
  // Настройка OpenGL
  InitializeOpenGL();

  InputManager = std::make_shared<UInputManager>();

  // TextRenderer will be set later via SetTextRenderer

  // Настройка callbacks
  SetupCallbacks();

  // Input manager creation
  InputManager->Initialize(Window);

  // Keep explicit flight-sim visibility reliable on Windows. The GLFW hint
  // requests an initially visible window, but some launch paths create the
  // context while the parent console is in the foreground. Re-show after GL
  // initialization so the operator gets a real window to inspect.
  if (visible)
  {
    glfwShowWindow(Window);
    glfwFocusWindow(Window);
    CubatariumLogInfo("Window",
                      glfwGetWindowAttrib(Window, GLFW_VISIBLE) == GLFW_TRUE
                          ? "Visible window shown"
                          : "Visible window request did not take effect");
  }

  IsInitialized = true;
  return true;
}

void UWindowManager::InitializeOpenGL()
{
  // Enable depth testing
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LESS);

  // MSAA off by default (window created without samples).
  glDisable(GL_MULTISAMPLE);

  // Enable blending for transparency
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  // Set clear color (sky)
  glClearColor(SkyColor.r, SkyColor.g, SkyColor.b, SkyColor.a);

  // Viewport configuration
  glViewport(0, 0, WindowWidth, WindowHeight);
}

void UWindowManager::SetupCallbacks()
{
  // Set callback functions
  glfwSetFramebufferSizeCallback(Window,
                                 UInputManager::GLFWFramebufferSizeCallback);
  glfwSetKeyCallback(Window, UInputManager::GLFWKeyCallback);
  glfwSetMouseButtonCallback(Window, UInputManager::GLFWMouseButtonCallback);
  glfwSetCursorPosCallback(Window, UInputManager::GLFWCursorPosCallback);
  glfwSetScrollCallback(Window, UInputManager::GLFWScrollCallback);
  glfwSetErrorCallback(ErrorCallback);
  glfwSetWindowCloseCallback(Window, WindowCloseCallback);
  glfwSetWindowUserPointer(Window, this);

  glfwSetWindowFocusCallback(
      Window,
      [](GLFWwindow *win, int focused)
      {
        auto *self =
            static_cast<UWindowManager *>(glfwGetWindowUserPointer(win));
        if (self && self->Application)
        {
          self->Application->HandleWindowFocus(focused == GLFW_TRUE);
        }
      });

  // Configure callbacks for InputManager
  InputManager->SetKeyCallback([this](KeyCode key, KeyState state, int Mods)
                               { HandleKeyEvent(key, state, Mods); });

  InputManager->SetMouseButtonCallback(
      [this](MouseButton Button, bool Pressed, glm::vec2 pos)
      { HandleMouseButtonEvent(Button, Pressed, pos); });

  InputManager->SetMouseMoveCallback([this](glm::vec2 pos, glm::vec2 delta)
                                     { HandleMouseMoveEvent(pos, delta); });

  InputManager->SetWindowResizeCallback(
      [this](int width, int height)
      { HandleWindowResizeEvent(width, height); });

  InputManager->SetMouseScrollCallback(
      [this](double Xoffset, double Yoffset)
      {
        if (!Application)
        {
          return;
        }
        const glm::vec2 pos = InputManager->GetMousePosition();
        const glm::ivec2 fbPos =
            CursorToFramebufferPixels(Window, pos.x, pos.y);
        if (Application->RouteScroll(Xoffset, Yoffset, fbPos.x, fbPos.y))
        {
          return;
        }
        if (World)
        {
          if (auto camera = World->GetCurrentUserCamera())
          {
            camera->UpdateMouseScroll(Xoffset, Yoffset);
          }
        }
      });

  glfwSetCharCallback(Window,
                      [](GLFWwindow *win, unsigned int Codepoint)
                      {
                        auto *self = static_cast<UWindowManager *>(
                            glfwGetWindowUserPointer(win));
                        if (self && self->Application)
                        {
                          self->Application->RouteChar(Codepoint);
                        }
                      });
}

void UWindowManager::ApplyPresentSettings()
{
  if (!Window || !Core)
  {
    return;
  }
  const bool vsync =
      Core->GetRenderSettings().VSync && !std::getenv("CUBA_ITEM_PERF_QA");
  const int interval = vsync ? 1 : 0;
  glfwSwapInterval(interval);
  CubatariumLogInfo("Window", std::string("ApplyPresentSettings vsync=") +
                                  (vsync ? "true" : "false") +
                                  " SwapInterval=" + std::to_string(interval));
}

namespace
{
nlohmann::json ReadModernPendingCausalRequest()
{
  const auto *path = std::getenv("CUBA_MODERN_ITEM_FIELD_OBSERVE");
  if (!path || !*path) return nlohmann::json::object();
  std::ifstream input{std::filesystem::path(path)};
  nlohmann::json request;
  input >> request;
  if (!request.value("require_causal_material", false)) return nlohmann::json::object();
  const auto world = request.at("world").get<std::string>();
  if (request.at("item_instance") != uint64_t{117625122491269154ull} ||
      request.at("cell") != nlohmann::json::array({-326,-60,51}) ||
      request.at("width") != 1280 || request.at("height") != 720 ||
      world.size() < 2 || world.substr(world.size() - 2) != "QA")
    throw std::runtime_error("Modern causal material R1 requires its original isolated item/route profile");
  return request;
}

// Diagnostic flights only. Queue ownership is per column, while lighting
// settlement and publication are properties of individual resident slices.
nlohmann::json PendingRouteLight(const UWorld &world)
{
  const auto focus = UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
  const int radius = world.GetStreamingFocusRadius();
  std::vector<glm::ivec2> columns;
  world.CollectPendingLightFocusColumns(focus, radius, columns, 128);
  const auto &blocks = world.GetBlockWorld();
  const auto &profile = blocks.GetVerticalProfile();
  const int minY = UChunkManager::WorldToChunk({0, profile.MinY, 0}).y;
  const int maxY = UChunkManager::WorldToChunk({0, profile.MaxY, 0}).y;
  const auto &mesh = world.GetMeshService();
  auto result = nlohmann::json::array();
  for (const auto &column : columns)
  {
    auto slices = nlohmann::json::array();
    for (int y = minY; y <= maxY; ++y)
    {
      const glm::ivec3 coord(column.x, y, column.y);
      const auto *chunk = blocks.GetChunkManager().GetChunk(coord);
      if (!chunk)
        continue;
      const bool drawable = mesh.HasDrawableGreedyMesh(coord);
      const bool dark = drawable && mesh.GetCache().ChunkHasFullyDarkFace(coord);
      nlohmann::json slice{{"y", y}, {"incarnation", chunk->GetIncarnation()},
          {"pending", world.IsPendingLightBeforeMeshSlice(coord)},
          {"settled", world.HasCurrentChunkSliceLightSettlement(coord)},
          {"drawable", drawable}, {"air", chunk->IsAirOnly()},
          {"field", chunk->GetLightFieldRevision()},
          {"meshed", mesh.GetCache().GetMeshedLightRevision(coord)},
          {"dark_face", dark}, {"stale_dark", dark && mesh.ChunkHasStaleDarkFaces(coord, blocks)}};
      if (drawable)
      {
        int sky = 0, emitted = 0;
        for (int ly = 0; ly < CHUNK_SIZE; ++ly)
          for (int lz = 0; lz < CHUNK_SIZE; ++lz)
            for (int lx = 0; lx < CHUNK_SIZE; ++lx)
            {
              const auto light = chunk->GetLightPackedLocal({lx, ly, lz});
              sky = std::max(sky, UnpackSky(light));
              emitted = std::max(emitted, UnpackBlock(light));
            }
        slice["max_sky"] = sky;
        slice["max_emitted"] = emitted;
      }
      slices.push_back(std::move(slice));
    }
    result.push_back({{"x", column.x}, {"z", column.y}, {"resident", std::move(slices)}});
  }
  return {{"focus", {focus.x, focus.z}}, {"radius", radius},
          {"count", world.CountPendingLightBeforeMeshNear(focus, radius)},
          {"columns", std::move(result)}};
}

nlohmann::json RenderCameraEvidence(const std::shared_ptr<UCamera> &camera, int width, int height)
{
  const auto vector = [](glm::vec3 v) { return nlohmann::json{v.x,v.y,v.z}; };
  const auto matrix = [](const glm::mat4 &value) {
    auto json = nlohmann::json::array();
    for (int col = 0; col != 4; ++col)
      for (int row = 0; row != 4; ++row) json.push_back(value[col][row]);
    return json;
  };
  const auto lens = camera->GetPerspectiveLens();
  return {{"position", vector(camera->GetRenderPosition())}, {"front", vector(camera->GetFront())},
    {"world_up", vector(camera->GetWorldUp())}, {"fov_deg", lens.VerticalFovDegrees},
    {"aspect_ratio", lens.AspectRatio}, {"near_plane", lens.NearPlane}, {"far_plane", lens.FarPlane},
    {"view", matrix(camera->GetViewMatrix())}, {"projection", matrix(camera->GetProjection())},
    {"viewport", {0,0,width,height}}};
}

std::unique_ptr<ItemSurfaceFieldObservation> ReadItemSurfaceFieldObservation()
{
  const char *path = std::getenv("CUBA_MODERN_ITEM_FIELD_OBSERVE");
  if (!path || !*path)
    return {};
  const char *captures = std::getenv("CUBA_FLIGHT_CAPTURE_DIR");
  if (!captures || !*captures)
    throw std::runtime_error("item field observation requires the flight capture directory");
  std::ifstream input{std::filesystem::path(path)};
  nlohmann::json request;
  input >> request;
  auto observation = std::make_unique<ItemSurfaceFieldObservation>();
  const auto &instance = request.at("item_instance");
  const auto &cell = request.at("cell");
  if (!instance.is_number_unsigned() || instance.get<uint64_t>() == 0 ||
      !cell.is_array() || cell.size() != 3 ||
      !std::all_of(cell.begin(), cell.end(), [](const auto &axis)
      {
        return axis.is_number_integer() && axis >= std::numeric_limits<int>::min() &&
               axis <= std::numeric_limits<int>::max();
      }))
    throw std::runtime_error("invalid item field observation identity");
  for (const auto *name : {"modern_item_pending.png", "modern_item_current.png",
                           "modern_item_field_summary.json"})
  {
    const auto output = std::filesystem::path(captures) / name;
    if (std::filesystem::exists(output) || std::filesystem::exists(output.string() + ".json") ||
        std::filesystem::exists(output.string() + ".item.json"))
      throw std::runtime_error("item field observation output already exists");
  }
  observation->ItemInstance = instance.get<uint64_t>();
  observation->Cell = {cell[0].get<int>(), cell[1].get<int>(), cell[2].get<int>()};
  return observation;
}

void WriteItemSurfaceFieldObservation(ItemSurfaceFieldObservation &observation,
                                        ItemSurfaceFieldPhase phase,
                                        const std::filesystem::path &png,
                                        const FlightCaptureReceipt &receipt)
{
  const auto &frame = observation.Frame;
  if (frame.RenderedFrameSequence == 0 || frame.RenderedFrameSequence != receipt.frameSequence)
    throw std::runtime_error("item issue and readback frame sequence mismatch");
  const auto &sample = frame.OwnSample;
  const auto vector = [](const auto &value)
  {
    auto json = nlohmann::json::array();
    for (glm::length_t axis = 0; axis < value.length(); ++axis)
      json.push_back(value[axis]);
    return json;
  };
  const auto matrix = [](const glm::mat4 &value)
  {
    auto json = nlohmann::json::array();
    for (int col = 0; col < 4; ++col)
      for (int row = 0; row < 4; ++row)
        json.push_back(value[col][row]);
    return json;
  };
  auto draws = nlohmann::json::array();
  for (const auto &draw : frame.Draws)
    draws.push_back(
        {{"primitive", draw.Primitive}, {"node", draw.Node}, {"material", draw.Material},
         {"index_count", draw.Indices}, {"program", draw.Program}, {"texture", draw.Texture},
         {"uniforms_present", draw.UniformsPresent}, {"uModel", matrix(draw.Model)},
         {"uMvp", matrix(draw.Mvp)}, {"uCamera", vector(draw.Camera)},
         {"uLightDirection", vector(draw.LightDirection)}, {"uFogColor", vector(draw.FogColor)},
         {"uEmissive", vector(draw.Emissive)}, {"uColor", vector(draw.Color)},
         {"uLightIntensity", draw.UniformGain}, {"uAmbient", draw.Ambient},
         {"uFog", draw.Fog}, {"uMetallic", draw.Metallic}, {"uRoughness", draw.Roughness},
         {"uInspectionMode", draw.InspectionMode}, {"uAlbedo", draw.AlbedoUnit},
         {"active_texture_unit", draw.ActiveTextureUnit}});
  const bool pending = phase == ItemSurfaceFieldPhase::Pending;
  const nlohmann::json report =
      {{"schema", "modern-loose-item-field-frame.v1"},
       {"phase", pending ? "pending" : "current"},
       {"capture_id", receipt.captureId},
       {"rendered_frame_sequence", frame.RenderedFrameSequence},
       {"receipt_frame_sequence", receipt.frameSequence},
       {"png", png.filename().string()}, {"source", "GL_BACK"},
       {"camera_position", receipt.position}, {"yaw", receipt.yaw}, {"pitch", receipt.pitch},
       {"world_epoch", frame.WorldEpoch}, {"streaming_frame_epoch", frame.StreamingFrameEpoch},
       {"body_id", frame.BodyId}, {"item_instance", observation.ItemInstance},
       {"on_support", frame.OnSupport},
       {"body_position", vector(frame.BodyPosition)}, {"sample_position", vector(frame.SamplePosition)},
       {"asset_path", frame.ModelPath.generic_string()},
       {"own_sample",
        {{"cell", vector(frame.SampleCell)}, {"physical", frame.Physical},
         {"rounded_cell_solid", frame.RoundedCellSolid},
         {"state", static_cast<int>(sample.state)}, {"ready", sample.IsReady()},
         {"packed", sample.packed ? nlohmann::json(static_cast<int>(*sample.packed)) : nlohmann::json{}},
         {"field_incarnation", sample.field_incarnation}, {"field_revision", sample.field_revision}}},
       {"presentation",
        {{"source", frame.OwnSampleUsed ? "current_own_sample" : "provisional_queue_light"},
         {"sky_block", vector(frame.PresentationPair)}, {"cpu_gain", frame.CpuGain}}},
       {"environment",
        {{"day_night_factor", frame.DayFactor}, {"moon_night_factor", frame.MoonFactor},
         {"weather_sky_attenuation", frame.SkyAttenuation},
         {"precipitation_intensity", frame.Precipitation}, {"min_ambient", frame.MinAmbient}}},
       {"render_inputs",
        {{"camera", vector(frame.ProfileCamera)}, {"light_direction", vector(frame.ProfileLightDirection)},
         {"fog_color", vector(frame.ProfileFogColor)}, {"ambient", frame.ProfileAmbient},
         {"fog_enabled", frame.FogEnabled}, {"fog_horizontal", frame.FogHorizontal},
         {"fog_start", frame.FogStart}, {"fog_end", frame.FogEnd}, {"fog_density", frame.FogDensity}}},
       {"framebuffer_srgb", frame.FramebufferSrgb}, {"actual_draws", std::move(draws)}};
  auto path = png;
  path += ".item.json";
  std::ofstream output(path);
  output << report.dump(2) << '\n';
  output.close();
  if (!output)
    throw std::runtime_error("unable to write the item field capture witness");
  (pending ? observation.PendingQueued : observation.CurrentQueued) =
      ItemSurfaceFieldObservation::CapturedIdentity{
          frame.RenderedFrameSequence, frame.WorldEpoch, sample.field_incarnation, frame.BodyId};
}

void WriteItemSurfaceFieldSummary(const ItemSurfaceFieldObservation &observation)
{
  const auto captures = std::filesystem::path(std::getenv("CUBA_FLIGHT_CAPTURE_DIR"));
  const auto written = [&](const char *name)
  {
    const auto png = captures / name;
    return std::filesystem::is_regular_file(png) &&
           std::filesystem::is_regular_file(png.string() + ".json") &&
           std::filesystem::is_regular_file(png.string() + ".item.json");
  };
  const bool pendingFiles = written("modern_item_pending.png");
  const bool currentFiles = written("modern_item_current.png");
  nlohmann::json summary =
      {{"schema", "modern-loose-item-field-observation.v1"},
       {"item_instance", observation.ItemInstance},
       {"cell", {observation.Cell.x, observation.Cell.y, observation.Cell.z}},
       {"pending_queued", observation.PendingQueued.has_value()},
       {"current_queued", observation.CurrentQueued.has_value()},
       {"pending_files_present", pendingFiles}, {"current_files_present", currentFiles},
       {"storage_inline",
        {{"scope_stack", sizeof(UItemSurfaceDrawAuditScope)},
         {"scope_tls_pointer", sizeof(UItemSurfaceDrawAuditScope::Current)},
         {"observer", sizeof(ItemSurfaceFieldObservation)}, {"frame", sizeof(ItemSurfaceFieldFrame)},
         {"primitive", sizeof(ItemSurfaceFieldPrimitive)}}}};
  if (observation.PendingQueued && observation.CurrentQueued)
  {
    const auto &pending = *observation.PendingQueued;
    const auto &current = *observation.CurrentQueued;
    const bool inOrder = pending.RenderedFrameSequence < current.RenderedFrameSequence;
    const bool sameBody = pending.WorldEpoch == current.WorldEpoch && pending.BodyId == current.BodyId;
    const bool sameField = sameBody && pending.FieldIncarnation == current.FieldIncarnation;
    summary["phase_pair"] =
        {{"pending_precedes_current", inOrder}, {"same_world_and_body", sameBody},
         {"same_field_incarnation", sameField},
         {"status", !inOrder || !sameField ? "nontransition" :
                    pendingFiles && currentFiles ? "ordered_same_field_observations" :
                                                  "incomplete_capture_files"}};
  }
  else
  {
    summary["phase_pair"] = {{"status", "incomplete_observation"}};
  }
  std::ofstream output(captures / "modern_item_field_summary.json");
  output << summary.dump(2) << '\n';
  output.close();
  if (!output)
    throw std::runtime_error("unable to write the item field observation summary");
}
} // namespace

void UWindowManager::Run(FlightCaptureGpuCheckpoint *captureCheckpoint)
{
  if (!IsInitialized)
  {
    std::cerr << "WindowManager not initialized" << std::endl;
    return;
  }

  IsRunning = true;
  ApplyPresentSettings();
  UFramePerfMonitor::EnsureSession();
  auto westWetProgress = WestWetProgressReceipt::Create();

  auto itemField = ReadItemSurfaceFieldObservation();
  const auto causalRequest = ReadModernPendingCausalRequest();
  std::unique_ptr<NativeModernPendingMaterialCapture> modernMaterial;
  std::unique_ptr<NativeSelectedLightRecovery> selectedRecovery;
  nlohmann::json inspectionAnchor;
  std::filesystem::path modernMaterialReport;
  bool modernMaterialWritten = false;
  if (!causalRequest.empty())
  {
    if (!World || !itemField)
      throw std::runtime_error("Modern causal material capture requires its world and selected item");
    const auto folder = std::filesystem::path(std::getenv("CUBA_FLIGHT_CAPTURE_DIR"));
    std::filesystem::create_directories(folder);
    modernMaterialReport = folder / "modern_pending.material-summary.json";
    if (std::filesystem::exists(modernMaterialReport))
      throw std::runtime_error("Modern causal material report must be fresh");
    modernMaterial = NativeModernPendingMaterialCapture::Create(
        folder, itemField->ItemInstance, itemField->Cell, causalRequest);
    selectedRecovery = std::make_unique<NativeSelectedLightRecovery>(
        *World, itemField->Cell, causalRequest.at("world").get<std::string>());
  }
  ULightPublicationObservationScope publicationScope(
      selectedRecovery ? &selectedRecovery->Publication : nullptr);
  const auto finishModernMaterial = [&] {
    if (!modernMaterial || modernMaterialWritten) return;
    selectedRecovery->Stop();
    modernMaterial->ReleaseScratch();
    auto report = modernMaterial->Serialize();
    report["causal"] = selectedRecovery->Serialize();
    report["inspection_anchor_camera"] = inspectionAnchor;
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    if (!WriteExclusiveFpDepthJson(modernMaterialReport, report))
      throw std::runtime_error("Cannot write fresh modern causal material summary");
#else
    throw std::runtime_error("Modern causal optical capture requires desktop OpenGL");
#endif
    modernMaterialWritten = true;
  };
  uint64_t rendered_frame_sequence = 0;
  bool capturedLoadFailure = false;
  std::unique_ptr<std::ofstream> frameReport;
  uint64_t reportFrames = 0;
  glm::vec3 lastRouteEye{};
  unsigned stationaryFrames = 0;
  // Route evidence uses the actual game viewport, independently of the QHD fixture.
  const char *route_path = std::getenv("CUBA_FLIGHT_ROUTE_REPORT");
  const bool observe_route = route_path && *route_path;
  if (observe_route)
    frameReport = std::make_unique<std::ofstream>(route_path);
  else if (const char *path = std::getenv("CUBA_FLIGHT_QHD_REPORT"); path && *path)
    frameReport = std::make_unique<std::ofstream>(path);
  while ((!glfwWindowShouldClose(Window) &&
          !(Application && Application->IsQuitRequested())) &&
         IsRunning)
  {
    if (selectedRecovery) selectedRecovery->BeginFrame(rendered_frame_sequence + 1);
    if (westWetProgress) westWetProgress->StartFrame(World.get(), rendered_frame_sequence);
    const auto frame_begin = std::chrono::high_resolution_clock::now();
    DeltaTime =
        std::chrono::duration<double>(frame_begin - LastFrameTime).count();
    LastFrameTime = frame_begin;

    {
      UFrameStageWatchdog::Scope stage("window.poll_events");
      glfwPollEvents();
    }

    if (World)
    {
      World->SetWallFrameDelta(DeltaTime);
    }

    // Flight-sim callbacks also advance autopilot state (camera pose and
    // synthetic key state). Apply that state before movement and streaming so
    // the renderer and streaming probes observe the same camera for this
    // frame. StopPredicate is therefore invoked once per frame, here.
    bool stop_before_update = false;
    {
      UFrameStageWatchdog::Scope stage("window.stop_predicate");
      stop_before_update = StopPredicate && StopPredicate();
    }
    if (stop_before_update)
    {
      IsRunning = false;
      break;
    }

    // Input processing
    const auto input_begin = std::chrono::high_resolution_clock::now();
    {
      UFrameStageWatchdog::Scope stage("window.process_input");
      ProcessInput();
    }
    const double input_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - input_begin)
            .count();
    const auto app_begin = std::chrono::high_resolution_clock::now();
    if (Application)
    {
      UFrameStageWatchdog::Scope stage("window.application_update");
      Application->Update(DeltaTime);
    }
    const double app_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - app_begin)
            .count();

    // Logic update (includes DoMovement → phys_ms)
    const auto world_begin = std::chrono::high_resolution_clock::now();
    {
      UFrameStageWatchdog::Scope stage("window.logic_update");
      Update();
    }
    const double world_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - world_begin)
            .count();
    if (World)
    {
      World->SetLastInputMs(input_ms);
      World->SetLastAppUpdateMs(app_ms);
      World->SetLastWorldTickMs(world_ms);
    }

    // Outside world_ms so autosave Init/Ticks do not inflate world_extra.
    {
      const auto t_autosave = std::chrono::high_resolution_clock::now();
      {
        UFrameStageWatchdog::Scope stage("window.autosave");
        TickBudgetedAutosave();
      }
      if (World)
      {
        World->SetLastAutosaveMs(
            std::chrono::duration<double, std::milli>(
                std::chrono::high_resolution_clock::now() - t_autosave)
                .count());
      }
    }

    // Rendering
    CUBA_FRAME_MARK;
    const auto render_begin = std::chrono::high_resolution_clock::now();
    {
      UFrameStageWatchdog::Scope stage("window.render");
      if (itemField && !(itemField->PendingQueued && itemField->CurrentQueued))
      {
        itemField->Frame = ItemSurfaceFieldFrame{};
        UItemSurfaceDrawAuditScope observation(nullptr, nullptr, itemField.get());
        itemField->Frame.RenderedFrameSequence = rendered_frame_sequence + 1;
        if (modernMaterial)
        {
          int width{}, height{};
          glfwGetFramebufferSize(Window, &width, &height);
          const auto camera = World->GetCurrentUserCamera();
          auto cameraInputs = camera ? RenderCameraEvidence(camera, width, height) : nlohmann::json{};
          if (inspectionAnchor.is_null() && PendingDiagnosticCapture == std::optional<unsigned>{27} &&
              width == 1280 && height == 720 && camera)
            inspectionAnchor = cameraInputs;
          const bool inVisit = !inspectionAnchor.is_null() && cameraInputs == inspectionAnchor &&
              DiagnosticCapturesQueued >= 27 && DiagnosticCapturesQueued <= 30 &&
              (!PendingDiagnosticCapture || (*PendingDiagnosticCapture >= 27 && *PendingDiagnosticCapture <= 29));
          const bool authority = modernMaterial->HasPending()
              ? selectedRecovery->HasFreshPublication()
              : selectedRecovery->HasHeldCompleteCalculation();
          nlohmann::json context = {{"camera", std::move(cameraInputs)},
            {"eligible_inspection", inVisit && authority && !modernMaterialWritten && !selectedRecovery->Failure()},
            {"visit", {{"inspection_capture_id", 27}, {"diagnostic_captures_queued", DiagnosticCapturesQueued},
              {"pending_diagnostic_capture", PendingDiagnosticCapture ? nlohmann::json(*PendingDiagnosticCapture) : nlohmann::json{}},
              {"rendered_frame_sequence", rendered_frame_sequence + 1}}},
            {"publication_controller", selectedRecovery->Serialize()}};
          modernMaterial->PrepareFrame(*itemField, std::move(context));
        }
        Render();
        if (modernMaterial && modernMaterial->HasPending() && !selectedRecovery->IsReleased())
          selectedRecovery->ReleaseAfterPending();
        if (modernMaterial && (modernMaterial->Complete() || selectedRecovery->Failure()))
          finishModernMaterial();
      }
      else
      {
        Render();
      }
      ++rendered_frame_sequence;
      if (frameReport && World && Application && Application->GetState() == AppState::InGame)
      {
        int w{}, h{}, fw{}, fh{};
        float sx{}, sy{};
        GLint viewport[4]{}, target = -1;
        glfwGetWindowSize(Window, &w, &h);
        glfwGetFramebufferSize(Window, &fw, &fh);
        glfwGetWindowContentScale(Window, &sx, &sy);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
        nlohmann::json row{{"frame", rendered_frame_sequence}, {"client", {w,h}},
            {"framebuffer", {fw,fh}}, {"scale", {sx,sy}}, {"target", target},
            {"viewport", {viewport[0],viewport[1],viewport[2],viewport[3]}}};
        if (const auto camera = World->GetCurrentUserCamera())
        {
          const auto eye = camera->GetPosition();
          row["eye"] = {eye.x, eye.y, eye.z};
          row["angles"] = {camera->GetYaw(), camera->GetPitch()};
          row["camera"] = RenderCameraEvidence(camera, fw, fh);
          row["streaming_frame_epoch"] = World->GetStreamingFrameEpoch();
          const auto &pt = World->GetPhysicsTelemetry();
          if (observe_route)
          {
            row["route"] = {{"holes", pt.VisualHoles}, {"missing", pt.FocusMissingMesh},
                {"hole_section", {pt.VisualHoleCx, pt.VisualHoleCy, pt.VisualHoleCz}},
                {"near_mesh_repair_pressure", pt.NearMeshRepairPressure},
                {"section", {pt.MissCx, pt.MissCy, pt.MissCz}}, {"distance", pt.MissHoriz},
                {"stage", pt.FocusMissColumnJobStage}, {"dirty", pt.FocusMissMeshDirty},
                {"building", pt.FocusMissBuildInFlight}, {"pending_upload", pt.FocusMissPendingGpuApply},
                {"drawable", pt.FocusMissDrawableMesh}, {"ready", pt.FocusMissSatisfyingMesh},
                {"blocked", pt.CameraMoveBlockedSubsteps}, {"underfeet", pt.UnderfeetHasMesh},
                {"pending_light", pt.PendingLightFocus}};
            stationaryFrames = eye == lastRouteEye ? stationaryFrames + 1 : 0;
            lastRouteEye = eye;
            if (stationaryFrames > 0 && stationaryFrames % 16 == 0)
              row["route_light"] = PendingRouteLight(*World);
          }
          row["mesh"] = {{"abort",pt.PhaseAbortHeavy}, {"progress",pt.MeshAbortProgressGranted},
                         {"limited",pt.MeshLimitedFrame}, {"prior_zero",pt.MeshPriorZero},
                         {"critical",pt.MeshAsyncCritical}, {"critical_ms",pt.MeshAsyncCriticalMs},
                         {"exceeded",pt.MeshAsyncExceeded}, {"post",pt.MeshAsyncBudget}, {"consumed",pt.MeshAsyncConsumed},
                         {"completed",pt.MeshAsyncCompleted}, {"deferred",pt.MeshAsyncDeferred},
                         {"schedule",pt.AbortScheduleFinal}, {"drain",pt.AbortDrainFinal},
                         {"first",pt.MeshDirtyScheduleOkFmN}, {"remesh",pt.MeshDirtyScheduleOkRemeshN},
                         {"drained",pt.MeshDirtyDrainN}, {"pressure",pt.MeshPipelineBackpressureActive},
                         {"waiting",pt.MeshPipelineCompletedWaitingN}, {"headroom",pt.MeshPipelineOutputHeadroomN}};
          row["world_epoch"] = World->GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
        }
        *frameReport << row.dump() << '\n';
        ++reportFrames;
      }
    }
    if (World)
    {
      World->SetLastRenderTotalMs(
          std::chrono::duration<double, std::milli>(
              std::chrono::high_resolution_clock::now() - render_begin)
              .count());
    }

    {
      static const bool flicker_trace =
          std::getenv("CUBA_LIGHT_FLICKER_TRACE") != nullptr;
      if (flicker_trace && World && Application &&
          Application->GetState() == AppState::InGame)
      {
        UMeshAuditDiagnostics::TraceFlickerFrame(*World);
      }
      static const bool flight_telemetry =
          std::getenv("CUBA_FLIGHT_TELEMETRY") != nullptr;
      if (flight_telemetry && World && Application &&
          Application->GetState() == AppState::InGame)
      {
        UMeshAuditDiagnostics::TraceFlightTelemetry(*World);
      }
    }
    // Opt-in oracle for see-through holes (CUBA_MESH_AUDIT_AFTER_SEC=<sec>):
    // one mesh_audit.json per process after the given in-game time.
    {
      static const float audit_after_sec =
          ReadFlightCaptureEnvFloat("CUBA_MESH_AUDIT_AFTER_SEC", -1.0f);
      static int audit_runs = 0;
      static std::chrono::steady_clock::time_point audit_t0{};
      if (audit_after_sec >= 0.0f && audit_runs < 2 && World && Application &&
          Application->GetState() == AppState::InGame)
      {
        const auto audit_now = std::chrono::steady_clock::now();
        if (audit_t0 == std::chrono::steady_clock::time_point{})
        {
          audit_t0 = audit_now;
        }
        if (std::chrono::duration<float>(audit_now - audit_t0).count() >=
            audit_after_sec + 20.0f * static_cast<float>(audit_runs))
        {
          const int audited = UMeshAuditDiagnostics::Run(
              *World, audit_runs == 0
                          ? std::filesystem::path()
                          : GetExecutableDirectory() / "mesh_audit_2.json");
          ++audit_runs;
          CubatariumLogInfo("MeshAudit",
                            "audited_chunks=" + std::to_string(audited));
        }
      }
    }

    // Opt-in visual evidence for visible flight-sim runs. Queue a back-buffer
    // readback before swap; PBO completion and PNG output are handled
    // asynchronously so evidence capture does not stall the flight.
    bool capture_front_after_swap = false;
    std::filesystem::path front_capture_path;
    uint32_t front_capture_index = 0;
    float front_capture_camera_x = 0.0f;
    float front_capture_camera_y = 0.0f;
    static const char *flight_capture_dir =
        std::getenv("CUBA_FLIGHT_CAPTURE_DIR");
    static const bool flight_capture_front_after_swap =
        ReadFlightCaptureEnvBool("CUBA_FLIGHT_CAPTURE_FRONT_AFTER_SWAP");
    // A rejected save never reaches the in-game capture path. Keep its
    // diagnostic image separate from numbered world and inspection frames.
    if (flight_capture_dir && *flight_capture_dir && Application &&
        Application->IsLoadFailureVisible())
    {
      if (!capturedLoadFailure)
        capturedLoadFailure = QueueFlightCapture(
            std::filesystem::path(flight_capture_dir) / "load-failure.png",
            0, 0.f, 0.f, GL_BACK);
      if (FlightCapture)
        FlightCapture->PollCompleted();
    }
    if (flight_capture_dir && flight_capture_dir[0] != '\0' && World &&
        Application && Application->GetState() == AppState::InGame)
    {
      if (!FlightCapture)
      {
        FlightCapture = std::make_unique<UFlightCaptureService>(captureCheckpoint != nullptr);
      }
      FlightCapture->PollCompleted();

      static const float capture_interval_seconds = std::clamp(
          ReadFlightCaptureEnvFloat("CUBA_FLIGHT_CAPTURE_INTERVAL_SEC", 15.0f),
          0.1f, 3600.0f);
      static const float capture_delay_seconds = std::clamp(
          ReadFlightCaptureEnvFloat("CUBA_FLIGHT_CAPTURE_DELAY_SEC", 0.0f),
          0.0f, 3600.0f);
      static const float capture_min_x = ReadFlightCaptureEnvFloat(
          "CUBA_FLIGHT_CAPTURE_MIN_X", -std::numeric_limits<float>::infinity());
      static const float capture_max_x = ReadFlightCaptureEnvFloat(
          "CUBA_FLIGHT_CAPTURE_MAX_X", std::numeric_limits<float>::infinity());
      static auto next_capture = std::chrono::steady_clock::time_point{};
      static bool capture_schedule_initialized = false;
      static uint32_t capture_index = 0;
      const auto capture_now = std::chrono::steady_clock::now();
      const auto camera = World->GetCurrentUserCamera();
      const float camera_x = camera ? camera->GetPosition().x
                                    : std::numeric_limits<float>::quiet_NaN();
      const bool inside_capture_x_range =
          camera_x >= capture_min_x && camera_x <= capture_max_x;
      if (!inside_capture_x_range)
      {
        // Capture immediately on each entry into the selected X interval.
        next_capture = std::chrono::steady_clock::time_point{};
        capture_schedule_initialized = false;
      }
      else
      {
        if (!capture_schedule_initialized)
        {
          next_capture =
              capture_now +
              std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                  std::chrono::duration<double>(capture_delay_seconds));
          capture_schedule_initialized = true;
        }
        std::optional<ItemSurfaceFieldPhase> itemPhase;
        if (itemField && !PendingDiagnosticCapture && camera &&
            itemField->Frame.Admissions == 1 && itemField->Frame.MatchingRequests == 1 &&
            !itemField->Frame.Draws.empty() &&
            itemField->Frame.RenderedFrameSequence == rendered_frame_sequence &&
            itemField->Frame.WorldEpoch == World->GetMeshService().GetCache().GetCaptureStore().WorldEpoch() &&
            itemField->Frame.StreamingFrameEpoch == World->GetStreamingFrameEpoch())
          itemPhase = itemField->Phase(itemField->Frame.OwnSample, itemField->Frame.SampleCell);
        const bool periodic = capture_now >= next_capture ||
            (observe_route && (World->GetPhysicsTelemetry().VisualHoles > 0 ||
                               World->GetPhysicsTelemetry().NearMeshRepairPressure > 0));
        if (PendingDiagnosticCapture || itemPhase || periodic)
        {
          if (PendingDiagnosticCapture || periodic)
            next_capture = capture_now +
                std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::duration<double>(capture_interval_seconds));
          std::ostringstream filename;
          if (PendingDiagnosticCapture)
          {
            filename << "inspection_" << std::setw(4) << std::setfill('0')
                     << *PendingDiagnosticCapture << ".png";
          }
          else if (itemPhase)
          {
            filename << (*itemPhase == ItemSurfaceFieldPhase::Pending
                             ? "modern_item_pending.png" : "modern_item_current.png");
          }
          else
          {
            filename << "frame_" << std::setw(3) << std::setfill('0')
                     << capture_index << ".png";
          }
          ++capture_index;
          const std::filesystem::path capture_path =
              std::filesystem::path(flight_capture_dir) / filename.str();
          {
            UFrameStageWatchdog::Scope stage("window.frame_capture");
            const uint32_t frame_index = capture_index - 1;
            const float camera_y =
                camera ? camera->GetPosition().y
                       : std::numeric_limits<float>::quiet_NaN();
            std::optional<FlightCaptureReceipt> receipt;
            const char *periodic = std::getenv("CUBA_FLIGHT_PERIODIC_RECEIPTS");
            const bool recordPeriodic = periodic && periodic[0] == '1' && !periodic[1];
            if ((PendingDiagnosticCapture || itemPhase || recordPeriodic) && camera)
            {
              const auto position = camera->GetPosition();
              receipt = FlightCaptureReceipt{PendingDiagnosticCapture.value_or(frame_index), rendered_frame_sequence,
                  {position.x, position.y, position.z}, camera->GetYaw(), camera->GetPitch()};
            }
            const auto itemReceipt = itemPhase ? receipt : std::nullopt;
            if (!QueueFlightCapture(capture_path, frame_index, camera_x, camera_y, GL_BACK,
                                    std::move(receipt)))
            {
              CubatariumLogInfo("FlightCapture",
                                "Unable to queue framebuffer capture index=" +
                                    std::to_string(frame_index) +
                                    " source=GL_BACK" +
                                    " camera_x=" + std::to_string(camera_x));
            }
            else
            {
              if (PendingDiagnosticCapture)
              {
                ++DiagnosticCapturesQueued;
                PendingDiagnosticCapture.reset();
              }
              if (itemPhase && itemReceipt)
                WriteItemSurfaceFieldObservation(*itemField, *itemPhase, capture_path, *itemReceipt);
              CubatariumLogInfo("FlightCapture",
                                "queued index=" + std::to_string(frame_index) +
                                    " source=GL_BACK" +
                                    " camera_x=" + std::to_string(camera_x) +
                                    " camera_y=" + std::to_string(camera_y) +
                                    " path=" + capture_path.string());
              capture_front_after_swap = flight_capture_front_after_swap && !itemPhase;
              if (capture_front_after_swap)
              {
                front_capture_path = capture_path.parent_path() /
                                     (capture_path.stem().string() + "_front" +
                                      capture_path.extension().string());
                front_capture_index = frame_index;
                front_capture_camera_x = camera_x;
                front_capture_camera_y = camera_y;
              }
            }
          }
        }
      }
    }

    const auto swap_begin = std::chrono::high_resolution_clock::now();
    {
      UFrameStageWatchdog::Scope stage("window.swap_buffers");
      glfwSwapBuffers(Window);
    }
    const auto swap_end = std::chrono::high_resolution_clock::now();
    if (capture_front_after_swap && FlightCapture)
    {
      UFrameStageWatchdog::Scope stage("window.frame_capture_front");
      if (!QueueFlightCapture(front_capture_path, front_capture_index,
                              front_capture_camera_x, front_capture_camera_y, GL_FRONT))
      {
        CubatariumLogInfo(
            "FlightCapture",
            "Unable to queue framebuffer capture index=" +
                std::to_string(front_capture_index) + " source=GL_FRONT" +
                " camera_x=" + std::to_string(front_capture_camera_x));
      }
      else
      {
        CubatariumLogInfo(
            "FlightCapture",
            "queued index=" + std::to_string(front_capture_index) +
                " source=GL_FRONT" +
                " camera_x=" + std::to_string(front_capture_camera_x) +
                " camera_y=" + std::to_string(front_capture_camera_y) +
                " path=" + front_capture_path.string());
      }
    }
    const auto frame_end = std::chrono::high_resolution_clock::now();
    const double swap_wait_ms =
        std::chrono::duration<double, std::milli>(swap_end - swap_begin)
            .count();
    const double frame_wall_ms =
        std::chrono::duration<double, std::milli>(frame_end - frame_begin)
            .count();
    RecordFrameTiming(swap_wait_ms, frame_wall_ms);
    if (westWetProgress) westWetProgress->FinishFrame(World.get(), rendered_frame_sequence);
  }
  if (westWetProgress) westWetProgress->DisarmFrame();
  if (frameReport)
  {
    *frameReport << nlohmann::json{{"frames", reportFrames}}.dump() << '\n';
    frameReport.reset();
  }

  StopFlightCapture(captureCheckpoint);
  finishModernMaterial();
  if (itemField)
    WriteItemSurfaceFieldSummary(*itemField);
  UCreaturePassTimingProbe::ShutdownSession();
  UFramePerfMonitor::Shutdown();
}

void UWindowManager::RecordFrameTiming(double swap_wait_ms,
                                       double frame_wall_ms)
{
  if (World)
  {
    World->SetLastSwapWaitMs(swap_wait_ms);
  }
  if (World && Application && Application->GetState() == AppState::InGame)
  {
    double interval = 2.0;
    if (Core)
    {
      interval = Core->GetUiSettings().PerfLogIntervalSec;
    }
    UFrameStageWatchdog::Scope stage("window.perf_emit");
    UCreaturePassTimingProbe::CompleteWindowFrame(frame_wall_ms, swap_wait_ms);
    UFramePerfMonitor::OnInGameFrame(*World, swap_wait_ms, interval,
                                     frame_wall_ms);
    Application->RecordItemPerformanceFrame(frame_wall_ms, swap_wait_ms);
  }
}

bool UWindowManager::QueueFlightCapture(const std::filesystem::path &path, uint32_t index,
                                         float cameraX, float cameraY, GLenum source,
                                         std::optional<FlightCaptureReceipt> receipt)
{
  if (!Window)
    return false;
  if (!FlightCapture)
    FlightCapture = std::make_unique<UFlightCaptureService>();
  return FlightCapture->QueueCapture(Window, path, index, cameraX, cameraY, source, std::move(receipt));
}

void UWindowManager::InspectFlightCaptureGpuBuffers(TerrainGpuBufferCensus &out) const
{
  if (FlightCapture)
    FlightCapture->InspectGpuBuffers(out);
}

void UWindowManager::SetFlightCaptureMemoryProbe(PngAllocationObserver observer)
{
  if (!FlightCapture)
    FlightCapture = std::make_unique<UFlightCaptureService>(true, observer);
}

FlightCaptureCpuStorage UWindowManager::InspectFlightCaptureCpuStorage() const
{
  return FlightCapture ? FlightCapture->InspectCpuStorage() : FlightCaptureCpuStorage{};
}

void UWindowManager::StopFlightCapture(FlightCaptureGpuCheckpoint *checkpoint)
{
  TerrainGpuBufferCensus names;
  if (checkpoint)
  {
    InspectFlightCaptureGpuBuffers(names);
    checkpoint->beforeShutdown = names.Read();
    checkpoint->cpuBeforeShutdown = InspectFlightCaptureCpuStorage();
  }
  if (FlightCapture)
  {
    FlightCapture->Shutdown();
    if (checkpoint)
      checkpoint->cpuAfterShutdown = InspectFlightCaptureCpuStorage();
  }
  FlightCapture.reset();
  if (checkpoint)
    checkpoint->afterShutdown = names.Read();
}

void UWindowManager::SetStopPredicate(std::function<bool()> predicate)
{
  StopPredicate = std::move(predicate);
}

void UWindowManager::SetAutopilotKey(KeyCode key, bool held)
{
  AutopilotKeys[static_cast<int>(key)] = held;
}

void UWindowManager::ClearAutopilotKeys() { AutopilotKeys.clear(); }

void UWindowManager::ProcessInput()
{
  InputManager->Update();

  if (Application && Application->WantsCaptureKeyboard())
  {
    if (World)
    {
      if (auto camera = World->GetCurrentUserCamera())
      {
        camera->ResetAllKeyStatus();
      }
    }
    return;
  }

  // UCamera control key processing
  if (World && Application && Application->GetState() == AppState::InGame)
  {
    auto camera = World->GetCurrentUserCamera();
    if (camera)
    {
      auto keyDown = [this](KeyCode key) -> bool
      {
        if (InputManager->IsKeyPressed(key))
        {
          return true;
        }
        if (Window && glfwGetKey(Window, static_cast<int>(key)) == GLFW_PRESS)
        {
          return true;
        }
        const auto it = AutopilotKeys.find(static_cast<int>(key));
        return it != AutopilotKeys.end() && it->second;
      };
      const bool shift_down =
          keyDown(KeyCode::Key_Shift) ||
          (Window && glfwGetKey(Window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS);
      const bool left_ctrl_down = keyDown(KeyCode::Key_Ctrl);
      const bool right_ctrl_down =
          Window && glfwGetKey(Window, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS;
      camera->UpdateKeyStatus(static_cast<int>(KeyCode::Key_W),
                              keyDown(KeyCode::Key_W));
      camera->UpdateKeyStatus(static_cast<int>(KeyCode::Key_S),
                              keyDown(KeyCode::Key_S));
      camera->UpdateKeyStatus(static_cast<int>(KeyCode::Key_A),
                              keyDown(KeyCode::Key_A));
      camera->UpdateKeyStatus(static_cast<int>(KeyCode::Key_D),
                              keyDown(KeyCode::Key_D));
      camera->UpdateKeyStatus(static_cast<int>(KeyCode::Key_Space),
                              keyDown(KeyCode::Key_Space));
      camera->UpdateKeyStatus(GLFW_KEY_LEFT_SHIFT, shift_down);
      camera->UpdateKeyStatus(GLFW_KEY_RIGHT_SHIFT, shift_down);
      camera->UpdateKeyStatus(GLFW_KEY_LEFT_CONTROL, left_ctrl_down);
      camera->UpdateKeyStatus(GLFW_KEY_RIGHT_CONTROL, right_ctrl_down);
    }
  }
}

void UWindowManager::Update()
{
  using clock = std::chrono::steady_clock;
  if (World)
  {
    // A loading paint can reuse the same UWorld before another streaming tick.
    World->GetMeshService().GetCache().ResetEarlyFluidSurfaceBudget();
    PhysicsTelemetry &tele = World->GetPhysicsTelemetryMutable();
    tele.ViewsMs = 0.0;
    tele.DoMovementMs = 0.0;
    tele.EnsureCollisionMs = 0.0;
    tele.CreatureTickMs = 0.0;
    tele.CameraDoMovementMs = 0.0;
    tele.CameraGroundSupportMs = 0.0;
    tele.CameraLocomotionMs = 0.0;
    tele.CameraHorizMoveMs = 0.0;
    tele.CameraSyncMs = 0.0;
    tele.EnvironmentTickMs = 0.0;
    tele.NpcIntentExecuteMs = 0.0;
    tele.ControlledInfluenceMs = 0.0;
    tele.VitalsTickMs = 0.0;
    tele.StatusEffectsTickMs = 0.0;
    tele.CreaturesTotal = 0;
    tele.CreaturesAiTicked = 0;
    tele.WorldCreaturesSkipped = 0;
    tele.PlayerLocomotionBlockMs = 0.0;
    tele.WorldAiAfterPlayerMs = 0.0;
    tele.CreaturesAiBudget = 0;
    tele.CreaturesAiDeferred = 0;
    tele.WorldStreamingPhaseMs = 0.0;
    tele.BlockInputMs = 0.0;
    tele.TickEnvMs = 0.0;
    tele.BreakCompleteN = 0;
    tele.BreakInflightRaceN = 0;
    tele.BreakDarkFaceN = 0;
    tele.PlaceCompleteN = 0;
    tele.PlaceEmissionN = 0;
    tele.AutosaveDeferredN = 0;
    tele.AutosaveSkippedTickN = 0;
    tele.DigSeamPendingN = 0;
    tele.DigSeamRemeshN = 0;
    tele.StaleRepairWaveN = 0;
    tele.StandRimDirtyN = 0;
    tele.StandRimImmN = 0;
    tele.EditLightEmission = 0;
    tele.FastRelightMs = 0.0;
    tele.EditToFirstMeshMs = 0.0;
  }

  if (Views)
  {
    const auto t0 = clock::now();
    {
      UFrameStageWatchdog::Scope stage("world.views_update");
      Views->UpdateFrameTime();
    }
    if (World)
    {
      World->GetPhysicsTelemetryMutable().ViewsMs =
          std::chrono::duration<double, std::milli>(clock::now() - t0).count();
    }
  }

  if (World && Application && Application->GetState() == AppState::InGame)
  {
    {
      const auto t0 = clock::now();
      UFrameStageWatchdog::Scope stage("world.do_movement");
      World->DoMovement();
      World->GetPhysicsTelemetryMutable().DoMovementMs =
          std::chrono::duration<double, std::milli>(clock::now() - t0).count();
    }
    // Era14: stream/mesh outside DoMovement so phys_ms stays locomotion-only.
    {
      const auto t0 = clock::now();
      UFrameStageWatchdog::Scope stage("world.streaming_phase");
      const auto phaseWorld = World;
      const auto phaseGeometry = Geometries;
      phaseWorld->TickWorldStreamingPhase({phaseGeometry.get(), [](void *owner,
          const UWorld &phase, const UBlockWorld &blocks, const UBlockRegistry &registry,
          UChunkMeshCache &cache, glm::ivec3 eye, uint64_t frameEpoch)
      {
        auto &geometry = *static_cast<UGeometryEngine *>(owner);
        if (auto *medium = geometry.BorrowFluidMediumForStreaming(&phase))
          medium->AdvanceMedium(blocks, registry, cache, eye, frameEpoch);
      }});
      World->GetPhysicsTelemetryMutable().WorldStreamingPhaseMs =
          std::chrono::duration<double, std::milli>(clock::now() - t0).count();
    }
    UFrameStageWatchdog::Scope break_stage("world.post_streaming_logic");
    if (World->ConsumeFlightSimBreakRequest())
    {
      if (auto camera = World->GetCurrentUserCamera())
      {
        World->UpdateIntersection(camera->GetPosition(), camera->GetFront());
      }
      glm::ivec3 target = World->GetBreakBlockPos();
      bool have_target = World->GetIsBlockIntersectionExists() &&
                         World->GetBlockWorld().GetBlock(target) != BLOCK_AIR;
      // An explicit target keeps a synthetic boundary witness independent of
      // physics camera correction and creature interaction range. This opt-in
      // does not affect ordinary block input.
      bool direct_break_target = false;
      if (const char *block_spec = std::getenv("CUBA_FLIGHT_BREAK_BLOCK"))
      {
        int x = 0;
        int y = 0;
        int z = 0;
        std::istringstream block_stream(block_spec);
        if (block_stream >> x >> y >> z)
        {
          target = glm::ivec3(x, y, z);
          direct_break_target = true;
          have_target = World->GetBlockWorld().GetBlock(target) != BLOCK_AIR;
        }
      }
      if (!have_target)
      {
        // Standing ocean save may look at empty air/water; break underfeet
        // solid.
        if (auto camera = World->GetCurrentUserCamera())
        {
          const glm::vec3 eye = camera->GetPosition();
          const int bx = static_cast<int>(std::floor(eye.x));
          const int by = static_cast<int>(std::floor(eye.y));
          const int bz = static_cast<int>(std::floor(eye.z));
          for (int dy = 1; dy <= 12 && !have_target; ++dy)
          {
            const glm::ivec3 cand(bx, by - dy, bz);
            const BlockId id = World->GetBlockWorld().GetBlock(cand);
            if (id == BLOCK_AIR)
            {
              continue;
            }
            if (!World->GetBlockRegistry().IsSolid(id))
            {
              continue;
            }
            target = cand;
            have_target = true;
          }
        }
      }
      if (have_target)
      {
        UCreature *controlled = World->GetControlledCreature();
        if (controlled && !direct_break_target)
        {
          CreatureIntent intent = controlled->GetIntent();
          intent.Influence = InfluenceIntent{};
          intent.Influence.Channel = InfluenceChannel::Dig;
          intent.Influence.TargetBlockPos = target;
          intent.Influence.HasTargetBlock = true;
          controlled->SetIntent(intent);
          InfluencePrediction pred = InfluenceResolver::Resolve(
              *World, *controlled, World->GetGameMode(), nullptr);
          InfluenceApplier::Apply(*World, pred, World->GetGameMode(),
                                  /*dt=*/1.0e6f);
          CreatureIntent cleared = controlled->GetIntent();
          cleared.Influence = InfluenceIntent{};
          controlled->SetIntent(cleared);
        }
        else
        {
          World->StartBreakSession(target);
          const bool completed = World->CompleteBreakSession();
          if (direct_break_target)
          {
            std::cout << "flight-sim: explicit break target=(" << target.x
                      << "," << target.y << "," << target.z
                      << ") completed=" << completed
                      << " after=" << World->GetBlockWorld().GetBlock(target)
                      << std::endl;
          }
        }
      }
      else if (direct_break_target)
      {
        std::cout << "flight-sim: explicit break target is not solid"
                  << std::endl;
      }
    }
    // Opt-in synthetic boundary witness: physics may snap the player back to
    // the ground after AppRunner selects the break target. Restore only the
    // diagnostic render eye after simulation so the centre ray and the broken
    // boundary block remain coincident. Ordinary runs never enter this branch.
    if (const char *eye_spec = std::getenv("CUBA_FLIGHT_BREAK_EYE"))
    {
      float x = 0.0f;
      float y = 0.0f;
      float z = 0.0f;
      float yaw = 0.0f;
      float pitch = 0.0f;
      std::istringstream eye_stream(eye_spec);
      if ((eye_stream >> x >> y >> z >> yaw >> pitch))
      {
        if (auto camera = World->GetCurrentUserCamera())
        {
          camera->SetPosition(glm::vec3(x, y, z));
          camera->SetOrientation(yaw, pitch);
        }
      }
    }
    if (BlockInput)
    {
      const auto t0 = clock::now();
      UFrameStageWatchdog::Scope stage("world.block_input");
      BlockInputContext ctx;
      ctx.World = World;
      ctx.Geometries = Geometries.get();
      ctx.Ui = Core ? &Core->GetUiSettings() : nullptr;
      ctx.Window = Window;
      ctx.App = Application.get();
      BlockInput->Tick(static_cast<float>(DeltaTime), ctx);
      World->GetPhysicsTelemetryMutable().BlockInputMs =
          std::chrono::duration<double, std::milli>(clock::now() - t0).count();
    }
    RefreshEditHotSticky();
    // DigSeam after BlockInput so dig Immediate is visible and we do not stack
    // a second Immediate on the dig frame (manual 215711).
    {
      PhysicsTelemetry &tele = World->GetPhysicsTelemetryMutable();
      UWorldMeshService &mesh = World->GetMeshService();
      UFrameStageWatchdog::Scope stage("world.dig_seam_drain");
      mesh.TickDigSeamDrain(World->GetBlockWorld(), World->GetBlockRegistry(),
                            &tele);
      tele.DigSeamPendingN = mesh.GetLastDigSeamPendingN();
      tele.DigSeamRemeshN = mesh.GetLastDigSeamRemeshN();
      if (tele.DigSeamRemeshN > 0)
      {
        tele.MeshImmediateCount = mesh.GetLastMeshImmediateCount();
        tele.MeshImmediateMs = mesh.GetLastMeshImmediateMs();
      }
    }
  }

  TickAutosaveTimer(std::chrono::steady_clock::now());
}

void UWindowManager::TickAutosaveTimer(std::chrono::steady_clock::time_point now)
{
  if (Core && World && Application &&
      Application->GetState() == AppState::InGame)
  {
    // Loading can exceed the interval; do not fire autosave on the first
    // InGame frame or the hitch starves streaming/flight for minutes.
    if (!SeenInGameForAutosave)
    {
      SeenInGameForAutosave = true;
      LastAutosaveTime = now;
    }
    else if (AutosaveEnabled && !AutosaveInProgress && !AutosaveRequested &&
             std::chrono::duration<double>(now - LastAutosaveTime).count() >=
                 KAutosaveIntervalSec)
    {
      // Do not advance LastAutosaveTime here — deferred Begin would burn the
      // interval (dig hitch manual 215711).
      AutosaveRequested = true;
    }
  }
  else
  {
    // Leaving the game for the menu: save the session there once. A save
    // begun before may have missed the last edits, start a fresh one.
    if (SeenInGameForAutosave && AutosaveEnabled && Core && World && Application &&
        Application->GetState() == AppState::MainMenu &&
        Application->HasWorldSession())
    {
      if (AutosaveInProgress)
        World->CancelCooperativeOperation();
      AutosaveInProgress = false;
      AutosaveRequested = true;
      AutosaveRetryAt = {};
    }
    SeenInGameForAutosave = false;
  }
}

bool UWindowManager::IsEditHotForAutosave() const
{
  // The world stands still in the menu, its last counters with it.
  if (!World || !Application || Application->GetState() != AppState::InGame)
  {
    return false;
  }
  const PhysicsTelemetry &tele = World->GetPhysicsTelemetry();
  if (tele.BreakCompleteN > 0 || tele.PlaceCompleteN > 0)
  {
    return true;
  }
  // Use per-frame Immediate count only — LastEditImmediateN is last-edit policy
  // size and stays non-zero across idle frames.
  if (World->GetMeshService().GetLastMeshImmediateCount() > 0)
  {
    return true;
  }
  return std::chrono::steady_clock::now() < EditHotUntil;
}

void UWindowManager::RefreshEditHotSticky()
{
  if (!World)
  {
    return;
  }
  const PhysicsTelemetry &tele = World->GetPhysicsTelemetry();
  if (tele.BreakCompleteN > 0 || tele.PlaceCompleteN > 0 ||
      World->GetMeshService().GetLastMeshImmediateCount() > 0)
  {
    EditHotUntil =
        std::chrono::steady_clock::now() +
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(KEditHotStickySec));
  }
}

void UWindowManager::TickBudgetedAutosave(std::chrono::steady_clock::time_point now)
{
  if (!AutosaveEnabled)
  {
    AutosaveRequested = false;
    AutosaveInProgress = false;
    AutosaveRetryAt = {};
    return;
  }
  const bool saves_here =
      Application && (Application->GetState() == AppState::InGame ||
                      (Application->GetState() == AppState::MainMenu &&
                       Application->HasWorldSession()));
  if (!World || !Core || !saves_here || !World->CanWriteOwnership())
  {
    if (Application && (AutosaveInProgress || AutosaveRequested))
    {
      AutosaveInProgress = false;
      AutosaveRequested = false;
      AutosaveRetryAt = {};
    }
    return;
  }
  PhysicsTelemetry &tele = World->GetPhysicsTelemetryMutable();
  if (AutosaveRequested && !AutosaveInProgress)
  {
    if (now < AutosaveRetryAt)
      return;
    if (IsEditHotForAutosave())
    {
      ++tele.AutosaveDeferredN;
      return;
    }
    const std::string folder = Core->GetActiveWorldFolder().string();
    if (folder.empty() || World->HasActiveCooperativeOperation())
    {
      // Keep AutosaveRequested so we retry next frame.
      return;
    }
    World->BeginCooperativeSave(folder);
    AutosaveInProgress = true;
    AutosaveRequested = false;
    AutosaveRetryAt = {};
    LastAutosaveTime = now;
  }
  if (!AutosaveInProgress)
  {
    return;
  }
  if (!World->HasActiveCooperativeOperation())
  {
    AutosaveInProgress = false;
    return;
  }
  if (IsEditHotForAutosave())
  {
    ++tele.AutosaveSkippedTickN;
    return;
  }
  UNullProgressSink sink;
  if (World->TickCooperativeSave(sink, /*chunkBudget=*/1))
  {
    const bool failed = !World->GetCooperativeSaveError().empty();
    const auto error = World->GetCooperativeSaveErrorCode();
    if (failed)
      CubatariumLogError("Autosave", World->GetCooperativeSaveError());
    World->ResumeAfterSessionSave();
    AutosaveInProgress = false;
    LastAutosaveTime = now;
    if (failed && error == std::errc::invalid_argument)
    {
      // An ID-table conflict cannot be fixed by retrying the same write.
      Application->ShowFatalSaveFailure(World->GetCooperativeSaveError());
    }
    else if (failed && SaveFailureNeedsNewLocation(error))
    {
      const bool disk_full = error == std::errc::no_space_on_device;
      Application->ShowFatalSaveFailure(
          disk_full ? "The save disk is full. Your latest changes remain in memory."
                    : "The current save location cannot store this world. Your latest changes remain in memory.");
    }
    else if (failed)
    {
      AutosaveRequested = true;
      // Unreadable terrain waits for the player's choice at the next explicit
      // save; retrying it every 250 ms would only repeat the 3 s wait.
      AutosaveRetryAt = now + (World->IsCooperativeSaveBlockedByUnreadableTerrain()
                                   ? std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                         std::chrono::duration<double>(KAutosaveIntervalSec))
                                   : std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                         kSaveRetryDelay));
    }
  }
}

bool UWindowManager::IsDiagnosticCaptureReady()
{
  // Pump zero-wait readbacks before the bot chooses its next stable pose.
  // This also gives diagnostic captures precedence over periodic captures.
  if (FlightCapture)
    FlightCapture->PollCompleted();
  return !PendingDiagnosticCapture &&
         (!FlightCapture || FlightCapture->CanQueueCapture());
}

void UWindowManager::Render()
{
  const char *animation = DiagnosticCameraStepActive && PendingDiagnosticCapture
                              ? std::getenv("CUBA_QHD_OPTICS_ANIMATION")
                              : nullptr;
  const ScopedDiagnosticAnimation sample(
      (animation && animation[0] == '1' && !animation[1]) ||
          (DiagnosticSteadyViewsActive && PendingDiagnosticCapture),
      PendingDiagnosticCapture.value_or(0));
  if (PendingDiagnosticCapture && Geometries)
    Geometries->RequestDiagnosticPixelProbe();
  if (World)
  {
    World->SetLastRenderWindowSetupMs(0.0);
  }
  if (Application)
  {
    const auto setup_begin = std::chrono::high_resolution_clock::now();
    Application->SetWindow(Window);
    int fb_w = WindowWidth;
    int fb_h = WindowHeight;
    if (Window)
    {
      glfwGetFramebufferSize(Window, &fb_w, &fb_h);
      if (fb_w > 0 && fb_h > 0)
      {
        WindowWidth = fb_w;
        WindowHeight = fb_h;
      }
      float content_scale_x = 1.f;
      float content_scale_y = 1.f;
      glfwGetWindowContentScale(Window, &content_scale_x, &content_scale_y);
      PlatformUiMetrics platform;
      platform.ContentScaleX = content_scale_x;
      platform.ContentScaleY = content_scale_y;
      Application->UpdateUiScale(fb_w, fb_h, platform);
    }
    if (World)
    {
      World->SetLastRenderWindowSetupMs(
          std::chrono::duration<double, std::milli>(
              std::chrono::high_resolution_clock::now() - setup_begin)
              .count());
    }
    Application->RenderFrame(fb_w, fb_h,
                             Views ? Views->GetDurationUpdateMks() : 0.0);
    return;
  }

  if (Geometries)
  {
    Geometries->PrepareFrameRendering();
    const glm::vec4 clear_color = Geometries->GetSkyColor();
    glClearColor(clear_color.r, clear_color.g, clear_color.b, clear_color.a);
  }
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

  if (Geometries && Views)
  {
    Geometries->Paint(WindowWidth, WindowHeight,
                      static_cast<double>(Views->GetDurationUpdateMks()));
  }
}

void UWindowManager::HandleKeyEvent(KeyCode key, KeyState state, int Mods)
{
  const int glfw_key = static_cast<int>(key);
  int glfw_action = GLFW_RELEASE;
  if (state == KeyState::Pressed)
  {
    glfw_action = GLFW_PRESS;
  }
  else if (state == KeyState::Repeated)
  {
    glfw_action = GLFW_REPEAT;
  }
  if (Application && Application->RouteKey(glfw_key, glfw_action, Mods))
  {
    return;
  }

  if (Application && Application->WantsCaptureKeyboard())
  {
    return;
  }

  if (!World)
  {
    return;
  }

  if (Application && Application->GetState() != AppState::InGame)
  {
    return;
  }

  const bool key_down =
      (state == KeyState::Pressed || state == KeyState::Repeated);

  // Update key states in camera
  if (auto camera = World->GetCurrentUserCamera())
  {
    camera->UpdateKeyStatus(static_cast<int>(key), key_down);
    if (static_cast<int>(key) == GLFW_KEY_RIGHT_SHIFT)
    {
      camera->UpdateKeyStatus(GLFW_KEY_LEFT_SHIFT, key_down);
    }
  }

  // Special key processing
  if (state == KeyState::Pressed)
  {
    if (key == KeyCode::Key_Space)
    {
      if (auto camera = World->GetCurrentUserCamera())
      {
        CreatureHabitat habitat = CreatureHabitat::Terrestrial;
        if (UCreature *controlled = World->GetControlledCreature())
        {
          if (const CreatureDefinition *def =
                  World->GetCreatureDefinition(controlled->GetTypeId()))
          {
            habitat = def->habitat;
          }
        }
        if (ModePolicy::AllowsFlight(World->GetGameMode(), habitat) &&
            camera->TryToggleFlightOnDoubleSpace() && Geometries)
        {
          const std::string msg =
              camera->GetFreeMove()
                  ? "Flight ON (Space up, Shift down, 2xSpace off)"
                  : "Flight mode OFF";
          Geometries->ShowTransientMessage(msg, 2.5);
        }
      }
    }
    else if (key == KeyCode::Key_F12)
    {
#ifndef __ANDROID__
      if (Application && World &&
          ModePolicy::AllowsQaSpawner(World->GetGameMode()))
      {
        UCreatureVisualQaSpawner spawner(*World);
        const bool batch = (Mods & GLFW_MOD_SHIFT) != 0;
        const CreatureVisualQaSpawnResult spawnResult =
            batch ? spawner.SpawnAllInGrid() : spawner.SpawnNextSpecies();
        if (Geometries)
        {
          Geometries->ShowTransientMessage(spawnResult.Message, 2.5);
        }
      }
#endif
    }
    else if (key == KeyCode::Key_Delete)
    {
      if (BlockInput)
      {
        BlockInputContext ctx;
        ctx.World = World;
        ctx.Geometries = Geometries.get();
        ctx.Ui = Core ? &Core->GetUiSettings() : nullptr;
        ctx.Window = Window;
        ctx.App = Application.get();
        BlockInput->OnKeyDelete(ctx);
      }
    }
    else if (key == KeyCode::Key_F8 &&
             !ModePolicy::AllowsWorldDebugKeys(
                 World->GetGameMode(),
                 Core && Core->GetUiSettings().DebugTools))
    {
      if (Geometries)
      {
        Geometries->ShowTransientMessage("Weather control is Creative-only",
                                         2.0);
      }
    }
    else if (key == KeyCode::Key_F8)
    {
      const UWorld::WeatherType current = World->GetEnvironmentState().Weather;
      UWorld::WeatherType next = UWorld::WeatherType::Clear;
      switch (current)
      {
      case UWorld::WeatherType::Clear:
        next = UWorld::WeatherType::Rain;
        break;
      case UWorld::WeatherType::Rain:
        next = UWorld::WeatherType::Storm;
        break;
      case UWorld::WeatherType::Storm:
        next = UWorld::WeatherType::Snow;
        break;
      case UWorld::WeatherType::Snow:
        next = UWorld::WeatherType::Cloudy;
        break;
      case UWorld::WeatherType::Cloudy:
      default:
        next = UWorld::WeatherType::Clear;
        break;
      }
      World->SetWeather(next, 1.2f);
      World->SetWeatherOverlayEnabled(true);
      World->SetWeatherParticlesEnabled(true);
      if (Geometries)
      {
        Geometries->ShowTransientMessage(
            "Weather: " + UWorld::WeatherTypeToString(next), 2.2);
      }
    }
    else if (key == KeyCode::Key_F9)
    {
      if (Geometries)
      {
        Geometries->SetShowHud(!Geometries->GetShowHud());
      }
    }
    else if (key == KeyCode::Key_F10)
    {
      if (Geometries)
      {
        Geometries->SetShowPerformance(!Geometries->GetShowPerformance());
      }
    }
    else if (key == KeyCode::Key_F11)
    {
      if (Geometries)
      {
        Geometries->SetShowCrosshair(!Geometries->GetShowCrosshair());
      }
    }
  }
}

void UWindowManager::ResetGameplayMouseCapture()
{
  if (World && Window)
  {
    double x = 0.0;
    double y = 0.0;
    glfwGetCursorPos(Window, &x, &y);
    double fb_x = x;
    double fb_y = y;
    CursorWindowToFramebuffer(Window, x, y, fb_x, fb_y);
    if (auto camera = World->GetCurrentUserCamera())
    {
      camera->ResetMouseMove(fb_x, fb_y);
    }
  }
}

void UWindowManager::CancelGameplayPointerInteraction()
{
  if (!BlockInput || !World)
  {
    return;
  }
  BlockInputContext ctx;
  ctx.World = World;
  ctx.Geometries = Geometries.get();
  ctx.Ui = Core ? &Core->GetUiSettings() : nullptr;
  ctx.Window = Window;
  ctx.App = Application.get();
  BlockInput->CancelPointerInteraction(ctx);
}

void UWindowManager::HandleMouseButtonEvent(MouseButton Button, bool Pressed,
                                            glm::vec2 pos)
{
  const glm::ivec2 fbPos = CursorToFramebufferPixels(Window, pos.x, pos.y);
  const int glfwButton = Button == MouseButton::Left ? GLFW_MOUSE_BUTTON_LEFT
                         : Button == MouseButton::Right
                             ? GLFW_MOUSE_BUTTON_RIGHT
                             : GLFW_MOUSE_BUTTON_MIDDLE;

  if (Application &&
      Application->RouteMouseButton(glfwButton, Pressed, fbPos.x, fbPos.y))
  {
    return;
  }

  if (!World || !BlockInput)
  {
    return;
  }
  if (Application && Application->GetState() != AppState::InGame)
  {
    return;
  }

  if (Application && Application->WantsCaptureMouse())
  {
    const bool allowPlace = Button == MouseButton::Left && !Pressed &&
                            Application->AllowsWorldMousePlacement();
    if (!allowPlace)
    {
      return;
    }
  }

  BlockInputContext ctx;
  ctx.World = World;
  ctx.Geometries = Geometries.get();
  ctx.Ui = Core ? &Core->GetUiSettings() : nullptr;
  ctx.Window = Window;
  ctx.App = Application.get();
  BlockInput->OnMouseButton(
      Button, Pressed,
      glm::vec2(static_cast<float>(fbPos.x), static_cast<float>(fbPos.y)), ctx);
}

void UWindowManager::HandleMouseMoveEvent(glm::vec2 pos, glm::vec2 delta)
{
  (void)delta;
  const glm::ivec2 fbPos = CursorToFramebufferPixels(Window, pos.x, pos.y);
  if (Application && Application->RouteMouseMove(fbPos.x, fbPos.y))
  {
    return;
  }

  if (!World)
  {
    return;
  }
  if (Application && Application->GetState() != AppState::InGame)
  {
    return;
  }
  if (Application && Application->WantsCaptureMouse())
  {
    return;
  }

  BlockInputContext ctx;
  ctx.World = World;
  ctx.Geometries = Geometries.get();
  ctx.Ui = Core ? &Core->GetUiSettings() : nullptr;
  ctx.Window = Window;
  ctx.App = Application.get();
  BlockInput->OnMouseMove(
      glm::vec2(static_cast<float>(fbPos.x), static_cast<float>(fbPos.y)),
      delta, ctx);
}

void UWindowManager::HandleWindowResizeEvent(int width, int height)
{
  WindowWidth = width;
  WindowHeight = height;
  glViewport(0, 0, width, height);

  const float aspect =
      static_cast<float>(width) / static_cast<float>(height ? height : 1);
  if (Views)
  {
    if (auto camera = Views->GetActiveCamera())
    {
      camera->SetViewportSize(width, height);
    }
  }
  if (World)
  {
    if (auto camera = World->GetCurrentUserCamera())
    {
      camera->SetViewportSize(width, height);
    }
  }

  if (TextRenderer)
  {
    TextRenderer->SetWindowSize(width, height);
  }
}

void UWindowManager::SetInstances(std::shared_ptr<UCore> core,
                                  std::shared_ptr<UWorld> world,
                                  std::shared_ptr<UGeometryEngine> geometries,
                                  std::shared_ptr<UViewEngine> views)
{
  Core = core;
  World = world;
  Geometries = geometries;
  Views = views;
}

void UWindowManager::SetApplication(std::shared_ptr<UApplication> application)
{
  Application = std::move(application);
}

void UWindowManager::SetTextRenderer(
    std::shared_ptr<UTextRenderer> text_renderer)
{
  TextRenderer = text_renderer;
  if (TextRenderer)
  {
    TextRenderer->SetWindowSize(WindowWidth, WindowHeight);
  }
}

void UWindowManager::Shutdown(DesktopShutdownCheckpoint *checkpoint)
{
  if (!IsInitialized)
  {
    return;
  }

  if (InputManager)
  {
    InputManager->Shutdown();
  }

  if (Window)
  {
    glfwMakeContextCurrent(Window);
  }

  TerrainGpuBufferCensus shutdownBuffers;
  RenderImageCensus shutdownImages;
  using Owners = std::tuple<std::weak_ptr<UApplication>, std::weak_ptr<UCore>,
      std::weak_ptr<UGeometryEngine>, std::weak_ptr<UWorld>, std::weak_ptr<UTextRenderer>, std::weak_ptr<UViewEngine>>;
  std::optional<Owners> owners;
  if (checkpoint && Window && glfwGetCurrentContext() == Window)
  {
    checkpoint->contextBefore = true;
    owners.emplace(Application, Core, Geometries, World, TextRenderer, Views);
    checkpoint->ownersBefore = std::apply([](const auto &...owner) { return std::array{!owner.expired()...}; }, *owners);
    if (Geometries)
    {
      Geometries->InspectTerrainGpuBuffers(shutdownBuffers);
      Geometries->InspectActorGpuBuffers(shutdownBuffers);
      Geometries->InspectGeometryGpuBuffers(shutdownBuffers);
      Geometries->InspectEffectsGpuBuffers(shutdownBuffers);
      Geometries->InspectRenderImages(shutdownImages);
    }
    if (World)
      if (const auto *pipeline = World->GetMeshService().GetCache().GetGpuMeshPipeline())
        pipeline->InspectGpuBuffers(shutdownBuffers);
    if (Application)
    {
      Application->InspectGuiGpuBuffers(shutdownBuffers);
      Application->InspectPreviewGpuBuffers(shutdownBuffers);
      Application->InspectIconReadbackGpuBuffers(shutdownBuffers);
      Application->InspectActorGpuBuffers(shutdownBuffers);
      Application->InspectRenderImages(shutdownImages);
    }
    CreatureMeshGpuCache::Instance().InspectGpuBuffers(shutdownBuffers);
    InspectCreatureBonePaletteGpu(shutdownBuffers);
    InspectPersistentComputeGpuBuffers(shutdownBuffers);
    InspectFlightCaptureGpuBuffers(shutdownBuffers);
    if (World)
      checkpoint->worldEpoch = World->GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    checkpoint->buffersBefore = shutdownBuffers.Read(&checkpoint->bufferIdentities);
    if (Geometries)
      checkpoint->dynamicMeshStorage = DynamicMeshStorage::Read(*Geometries);
    checkpoint->imagesBefore = shutdownImages.Read();
    checkpoint->beforeOwners = ReadWindowsMemoryCheckpoint(WindowsMemoryDetail::ModuleImages, &checkpoint->tlsHistory);
  }

  StopFlightCapture();

  if (World)
  {
    World->PrepareForShutdown();
  }

  if (Application)
  {
    Application->PrepareForShutdown();
  }

  Application.reset();

  TextRenderer.reset();
  Geometries.reset();
  Views.reset();
  World.reset();
  if (Window && glfwGetCurrentContext() == Window)
  {
    if (Core)
    {
      if (const auto atlases = Core->GetTextureCubeStorage())
        atlases->Clear();
      if (const auto textures = Core->GetCreatureTextureStorage())
        textures->Clear();
    }
    ItemGltfTextureCache::ClearForContextShutdown();
    ReleasePersistentComputeGpuStorage();
  }
  Core.reset();

  if (owners)
  {
    checkpoint->contextAfterOwners = glfwGetCurrentContext() == Window;
    checkpoint->ownersRetired = std::apply([](const auto &...owner) { return std::array{owner.expired()...}; }, *owners);
    owners.reset();
    if (checkpoint->contextAfterOwners)
    {
      checkpoint->buffersAfter = shutdownBuffers.Read();
      for (auto &buffer : checkpoint->bufferIdentities)
        buffer.retired = !glIsBuffer(buffer.name);
      checkpoint->imagesAfter = shutdownImages.Read();
    }
    checkpoint->afterOwners = ReadWindowsMemoryCheckpoint(WindowsMemoryDetail::ModuleImages, &checkpoint->tlsHistory);
  }

  if (Window)
  {
    const auto retired_transparent_context=reinterpret_cast<uintptr_t>(Window);
    glfwDestroyWindow(Window);
    west_transparent_guard::ContextDestroyed(retired_transparent_context);
    Window = nullptr;
  }

  if (checkpoint)
  {
    checkpoint->contextReleased = checkpoint->contextBefore && !glfwGetCurrentContext();
#ifdef _WIN32
    if (checkpoint->contextReleased && !wglGetCurrentContext())
      checkpoint->gpuAfterWindowDestroy = ReadWindowsGpuMemory();
#endif
  }
  glfwTerminate();
  IsInitialized = false;
  IsRunning = false;
  if (checkpoint)
  {
#ifdef _WIN32
    checkpoint->contextReleased = checkpoint->contextReleased && !wglGetCurrentContext();
#endif
    checkpoint->afterContext = ReadWindowsMemoryCheckpoint(WindowsMemoryDetail::ModuleImages, &checkpoint->tlsHistory);
  }
}

void UWindowManager::RenderUI()
{
  if (!TextRenderer)
  {
    return;
  }

  UGlStateScope glGuard(kGlMaskOverlay2D);
  glDisable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  // Display hints
  RenderHelpText();
}

void UWindowManager::RenderHelpText()
{
  if (!TextRenderer)
    return;

  float y = WindowHeight - 30.0f; // Margin from top of screen
  float scale = 1.0f;
  glm::vec3 text_color(1.0f, 1.0f, 1.0f); // White color

  // Main control hints in English
  std::vector<std::string> help_lines = {
      "WASD - Move, Space - Jump, dbl Space - Fly, F5 - Cycle view, "
      "Q/E - Iso camera snap, RMB - Iso orbit, LMB - Place/break at cursor, "
      "RMB hold - Look, ` - Console",
      "Classic: mouse look, LMB break, RMB place; Cubatarium: RMB "
      "look",
      "Shift+F10 - Procedural world (from config), Shift+F12 - Heightmap, "
      "Shift+F11 - Flat",
      "Delete - Remove block, F8 weather, F9 HUD, F10 perf, F11 crosshair"};

  for (const auto &line : help_lines)
  {
    TextRenderer->RenderText(line, 10.0f, y, scale, text_color);
    y -= 25.0f; // Margin between lines
  }
}

void UWindowManager::SetWindowSize(int width, int height)
{
  if (Window)
  {
    glfwSetWindowSize(Window, width, height);
  }
}

void UWindowManager::SetFullscreen(bool fullscreen)
{
  if (Window)
  {
    GLFWmonitor *monitor = glfwGetPrimaryMonitor();
    const GLFWvidmode *mode = glfwGetVideoMode(monitor);

    if (fullscreen)
    {
      glfwSetWindowMonitor(Window, monitor, 0, 0, mode->width, mode->height,
                           mode->refreshRate);
    }
    else
    {
      glfwSetWindowMonitor(Window, nullptr, 100, 100, 1280, 720, 0);
    }
  }
}

bool UWindowManager::ShouldClose() const
{
  return glfwWindowShouldClose(Window);
}

// Methods for sky color management
void UWindowManager::SetSkyColor(float r, float g, float b, float a)
{
  SkyColor = glm::vec4(r, g, b, a);
  glClearColor(r, g, b, a);
  if (Geometries)
  {
    Geometries->SetSkyColor(r, g, b, a);
  }
}

void UWindowManager::SetSkyColor(const glm::vec4 &color)
{
  SkyColor = color;
  glClearColor(color.r, color.g, color.b, color.a);
  if (Geometries)
  {
    Geometries->SetSkyColor(color.r, color.g, color.b, color.a);
  }
}

glm::vec4 UWindowManager::GetSkyColor() const { return SkyColor; }

void UWindowManager::SetGradientSky(bool useGradient)
{
  UseGradientSky = useGradient;
  if (Geometries)
  {
    Geometries->SetGradientSky(useGradient);
  }
}

bool UWindowManager::IsGradientSky() const { return UseGradientSky; }

// GLFW callback functions
void UWindowManager::FramebufferSizeCallback(GLFWwindow *window, int width,
                                             int height)
{
  UInputManager::GLFWFramebufferSizeCallback(window, width, height);
}

void UWindowManager::KeyCallback(GLFWwindow *window, int key, int scancode,
                                 int Action, int Mods)
{
  UInputManager::GLFWKeyCallback(window, key, scancode, Action, Mods);
}

void UWindowManager::MouseButtonCallback(GLFWwindow *window, int Button,
                                         int Action, int Mods)
{
  UInputManager::GLFWMouseButtonCallback(window, Button, Action, Mods);
}

void UWindowManager::CursorPosCallback(GLFWwindow *window, double xpos,
                                       double ypos)
{
  UInputManager::GLFWCursorPosCallback(window, xpos, ypos);
}

void UWindowManager::ScrollCallback(GLFWwindow *window, double Xoffset,
                                    double Yoffset)
{
  UInputManager::GLFWScrollCallback(window, Xoffset, Yoffset);
}

void UWindowManager::ErrorCallback(int error, const char *description)
{
  std::ostringstream oss;
  oss << "GLFW error " << error << ": "
      << (description ? description : "(no description)");
  CubatariumLogInfo("GLFW", oss.str());
}

void UWindowManager::WindowCloseCallback(GLFWwindow *w)
{
  auto *self = static_cast<UWindowManager *>(glfwGetWindowUserPointer(w));
  if (self && self->Application)
  {
    if (self->Application->TryBeginShutdownFromWindowClose())
    {
      glfwSetWindowShouldClose(w, GLFW_FALSE);
      return;
    }
  }
  if (self && self->Core)
  {
    self->Core->SaveSystem("config.json");
  }
}

} // namespace cutum
