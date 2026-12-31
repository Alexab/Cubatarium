#include "App/Diagnostics/FlightCaptureService.h"

#define GLFW_INCLUDE_NONE
#include "Core/Platform/Log.h"
#include "Core/Memory/NativeThreadStack.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Gpu/TerrainGpuBuffers.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace cutum
{

namespace
{

struct PackCaptureScope
{
  static constexpr std::array<GLenum, 4> Fields{
      GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS,
      GL_PACK_SKIP_PIXELS};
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
    glBindFramebuffer(GL_READ_FRAMEBUFFER,
                      static_cast<GLuint>(ReadFramebuffer));
  }
};

} // namespace

UFlightCaptureService::UFlightCaptureService(
    bool sampleCodec, PngAllocationObserver probe,
    std::chrono::milliseconds encoderDelay)
    : SampleCodec(sampleCodec), Probe(probe), EncoderDelay(encoderDelay),
      Worker([this] { WorkerLoop(); })
{
}

UFlightCaptureService::~UFlightCaptureService() { Shutdown(); }

FlightCaptureCpuStorage UFlightCaptureService::InspectCpuStorage()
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
  snapshot.workerHandleObserved =
      Worker.joinable() &&
      GetHandleInformation(Worker.native_handle(), &flags) != 0;
#endif
  return snapshot;
}

void UFlightCaptureService::InspectGpuBuffers(TerrainGpuBufferCensus &out) const
{
  for (const PboSlot &slot : PboSlots)
    out.Add(TerrainGpuBufferRole::WindowCapture, slot.Buffer);
}

bool UFlightCaptureService::HasPendingGpuReadback() const
{
  return std::any_of(PboSlots.begin(), PboSlots.end(),
                     [](const PboSlot &slot) { return slot.Busy; });
}

bool UFlightCaptureService::CanQueueCapture() const
{
  return std::any_of(PboSlots.begin(), PboSlots.end(),
                     [](const PboSlot &slot) { return !slot.Busy; });
}

void UFlightCaptureService::PollCompleted()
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

bool UFlightCaptureService::QueueCapture(
    GLFWwindow *window, const std::filesystem::path &path, uint32_t index,
    float camera_x, float camera_y, GLenum source_buffer,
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
      path.filename().native().size() > 255 - suffix ||
      !RgbaPngRequestUpper(width, height))
    return false;
  const auto extentBytes = RgbaPngInputBytes(width, height);
  if (!extentBytes ||
      extentBytes > static_cast<size_t>(std::numeric_limits<GLsizeiptr>::max()))
  {
    return false;
  }
  const auto byte_count = static_cast<GLsizeiptr>(extentBytes);
  Frame payload{width,    height,   path,          index,
                camera_x, camera_y, source_buffer, {},
                std::move(receipt)};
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

void UFlightCaptureService::Shutdown()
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

void UFlightCaptureService::ObserveCpuStorage()
{
  const auto &s = Cpu.current;
  if (s.LiveBytes() > Cpu.atPeakLive.LiveBytes())
    Cpu.atPeakLive = s;
  if (s.AdmittedBytes() > Cpu.atPeakAdmission.AdmittedBytes())
    Cpu.atPeakAdmission = s;
  if (s.TrackedLiveBytes() > Cpu.atPeakTracked.TrackedLiveBytes())
    Cpu.atPeakTracked = s;
  Cpu.peakCodecLiveRequestBytes =
      std::max(Cpu.peakCodecLiveRequestBytes, s.codecLiveRequestBytes);
}

void UFlightCaptureService::ObserveCodec(void *context, size_t live,
                                         size_t pending) noexcept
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

bool UFlightCaptureService::CopyPixels(PboSlot &slot)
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
  const void *mapped = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0,
                                        slot.StoreBytes, GL_MAP_READ_BIT);
  bool copied = false;
  if (mapped)
  {
    std::memcpy(pixels.data(), mapped, pixels.size());
    copied = glUnmapBuffer(GL_PIXEL_PACK_BUFFER) == GL_TRUE;
  }
  glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(previous));
  return copied;
}

void UFlightCaptureService::ReleaseSlot(PboSlot &slot)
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

bool UFlightCaptureService::QueueImage(PboSlot &slot, bool wait_for_space)
{
  std::unique_lock<std::mutex> lock(Mutex);
  if (wait_for_space)
  {
    QueueSpaceAvailable.wait(
        lock, [this]
        { return Cpu.current.queuedFrames < KMaxQueuedImages || StopWorker; });
  }
  if (Cpu.current.queuedFrames >= KMaxQueuedImages || StopWorker)
  {
    return false;
  }
  const auto charge = slot.Payload.Pixels.capacity();
  const auto pathCharge = slot.Payload.PathBytes;
  const bool hasReceipt = slot.Payload.Receipt.has_value();
  ImageJobs[(QueueHead + Cpu.current.queuedFrames) % KMaxQueuedImages] =
      std::move(slot.Payload);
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

void UFlightCaptureService::PollCompletedForShutdown()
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

bool UFlightCaptureService::WriteOutput(const std::filesystem::path &path,
                                        const unsigned char *data,
                                        size_t length,
                                        FlightCaptureOutput output,
                                        size_t temporaryBytes)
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
    Cpu.peakOpenFiles =
        std::max(Cpu.peakOpenFiles, Cpu.current.liveOutputFiles);
    Cpu.current.writeTemporaryBytes = temporaryBytes;
    ObserveCpuStorage();
    if (SampleCodec)
    {
      auto &sample = Cpu.lastWrite[static_cast<size_t>(output)];
      DWORD flags{}, handles{};
      sample.capture = Cpu.current;
      sample.payloadBytes = length;
      sample.fileHandleObserved =
          GetHandleInformation(file.handle, &flags) != 0;
      sample.workerThreadId = GetCurrentThreadId();
      sample.workerStack = ReadCurrentNativeStack();
      sample.processHandlesObserved =
          GetProcessHandleCount(GetCurrentProcess(), &handles) != 0;
      sample.processHandles = handles;
      sample.process = ReadWindowsProcessMemory();
    }
  }
  size_t offset = 0;
  while (offset < length)
  {
    const auto request =
        static_cast<DWORD>(std::min<size_t>(length - offset, MAXDWORD));
    DWORD written{};
    if (!WriteFile(file.handle, data + offset, request, &written, nullptr) ||
        !written)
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
  file.write(reinterpret_cast<const char *>(data),
             static_cast<std::streamsize>(length));
  file.close();
  return !file.fail();
#endif
}

void UFlightCaptureService::WorkerLoop()
{
  const NativeThreadStackOwner nativeStack(NativeThreadKind::FrameCapture);
  for (;;)
  {
    Frame frame;
    {
      std::unique_lock<std::mutex> lock(Mutex);
      WorkAvailable.wait(
          lock, [this] { return StopWorker || Cpu.current.queuedFrames != 0; });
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
    if (EncoderDelay.count() > 0)
      std::this_thread::sleep_for(EncoderDelay);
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
      saved =
          !ec &&
          EncodeRgbaPng({frame.Pixels.data(), frame.Pixels.size(), frame.Width,
                         frame.Height, true},
                        &output,
                        [](void *context, const unsigned char *png,
                           size_t length, size_t)
                        {
                          auto &out = *static_cast<Output *>(context);
                          if (!out.service.WriteOutput(
                                  out.frame.Path, png, length,
                                  FlightCaptureOutput::Png, 0))
                            return false;
                          if (out.frame.Receipt)
                            for (size_t i = 0; i < length; ++i)
                            {
                              out.checksum ^= png[i];
                              out.checksum *= 1099511628211ull;
                            }
                          return true;
                        },
                        SampleCodec ? PngAllocationObserver{this, ObserveCodec}
                                    : PngAllocationObserver{});
      if (saved && frame.Receipt)
      {
        // Bind the completed encoder output to the immutable readback pose.
        const auto base = frame.Path.filename();
        const auto name = base.u8string();
        auto receiptPath = frame.Path;
        receiptPath += ".json";
        const auto text = EncodeFlightCaptureReceipt(
            *frame.Receipt, frame.Index, frame.Width, frame.Height,
            output.checksum,
            {reinterpret_cast<const char *>(name.data()), name.size()},
            frame.SourceBuffer == GL_FRONT);
        StlSourceStorage storage;
        storage.Text(base.native());
        storage.Text(name);
        storage.Text(receiptPath.native());
        storage.Text(text);
        saved = WriteOutput(
            receiptPath, reinterpret_cast<const unsigned char *>(text.data()),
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
              std::to_string(frame.CameraY) + " path=" +
              std::string(path.begin(), path.end()));
    }
    {
      std::lock_guard lock(Mutex);
      frame = Frame{};
      Cpu.current.encoderPathBytes = 0;
      Cpu.current.encoderReceipt = 0;
    }
  }
}

} // namespace cutum
