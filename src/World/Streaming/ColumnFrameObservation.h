#pragma once
#include <cstdlib>
#include <cstdint>

namespace cutum
{
class UWorld;

// Off by default. A row is collected before the corresponding main-thread
// producer, while its admission arguments and previous owners are still live.
struct ColumnFrameObservation
{
  enum Stage { Face, Recovery, Flow, PreGpu, Rebuild, SecondGpu, Async, ExtraGpu, Relight };
  static const char *Path() noexcept
  {
    static const char *path = std::getenv("CUBATARIUM_COLUMN_FRAME_TRACE");
    return path;
  }
  static void Read(UWorld &world, Stage stage, int budget, int schedule, uint64_t retry) noexcept;
};
}
