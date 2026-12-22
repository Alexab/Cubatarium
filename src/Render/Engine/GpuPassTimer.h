#pragma once

#include "Render/GlIncludes.h"
#include <array>
#include <cstdint>
#include <cstdlib>
#include <fstream>

namespace cutum
{

/// GPU time of the scene passes, for diagnosis only. CUBA_GPU_PASS_TIMING=<file>
/// turns it on; every line is "frame pass milliseconds". A pass lasts from its
/// mark to the next one. Results are read several frames later, never waited
/// for: a ring slot whose results are not ready skips the new frame.
class UGpuPassTimer
{
public:
  static UGpuPassTimer &Get()
  {
    static UGpuPassTimer timer;
    return timer;
  }

  /// First mark of a frame; closes the previous frame.
  void BeginFrame(const char *pass)
  {
    if (!Path)
    {
      return;
    }
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    if (!Ready && !Initialize())
    {
      return;
    }
    ++FrameNumber;
    Slot &slot = Slots[FrameNumber % Slots.size()];
    Current = Collect(slot) ? &slot : nullptr;
    if (Current)
    {
      Current->frame = FrameNumber;
      Current->count = 0;
    }
    Mark(pass);
#else
    (void)pass;
#endif
  }

  void Mark(const char *pass)
  {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    if (!Current || Current->count >= kMarks)
    {
      return;
    }
    Current->names[Current->count] = pass;
    glQueryCounter(Current->queries[Current->count], GL_TIMESTAMP);
    ++Current->count;
#else
    (void)pass;
#endif
  }

  void EndFrame()
  {
    Mark("end");
    Current = nullptr;
  }

private:
  static constexpr int kMarks = 16;
  struct Slot
  {
    std::array<GLuint, kMarks> queries{};
    std::array<const char *, kMarks> names{};
    uint64_t frame{0};
    int count{0};
  };

  UGpuPassTimer()
  {
    const char *path = std::getenv("CUBA_GPU_PASS_TIMING");
    Path = path && *path ? path : nullptr;
  }

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  bool Initialize()
  {
    GLint bits = 0;
    if (glQueryCounter && glGetQueryObjectui64v)
    {
      glGetQueryiv(GL_TIMESTAMP, GL_QUERY_COUNTER_BITS, &bits);
    }
    Log.open(Path, std::ios::trunc);
    if (bits <= 0 || !Log)
    {
      Path = nullptr;
      return false;
    }
    for (Slot &slot : Slots)
    {
      glGenQueries(kMarks, slot.queries.data());
    }
    Ready = true;
    return true;
  }

  /// True when the slot is free, its results written out if it held any.
  bool Collect(Slot &slot)
  {
    if (slot.count < 2)
    {
      return true;
    }
    GLint available = GL_FALSE;
    glGetQueryObjectiv(slot.queries[slot.count - 1], GL_QUERY_RESULT_AVAILABLE,
                       &available);
    if (!available)
    {
      return false;
    }
    GLuint64 previous = 0;
    for (int i = 0; i < slot.count; ++i)
    {
      GLuint64 time = 0;
      glGetQueryObjectui64v(slot.queries[i], GL_QUERY_RESULT, &time);
      if (i > 0)
      {
        Log << slot.frame << ' ' << slot.names[i - 1] << ' '
            << static_cast<double>(time - previous) * 1e-6 << '\n';
      }
      previous = time;
    }
    slot.count = 0;
    return true;
  }
#endif

  std::array<Slot, 8> Slots{};
  Slot *Current{nullptr};
  std::ofstream Log;
  uint64_t FrameNumber{0};
  const char *Path{nullptr};
  bool Ready{false};
};

} // namespace cutum
