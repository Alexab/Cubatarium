#ifndef BLOCKINSPECTDIAGNOSTICS_H
#define BLOCKINSPECTDIAGNOSTICS_H

#include "World/Math/BlockTypes.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>

namespace cutum
{

class UWorld;
struct BlockRayHit;

using BlockGpuTextureInspector =
    std::function<uint32_t(BlockId, bool *out_has_entry)>;

class UBlockInspectDiagnostics
{
public:
  static std::filesystem::path DefaultLogPath();
  static bool ClearLog();
  static int CaptureFromCrosshair(
      const UWorld &world,
      const BlockGpuTextureInspector &inspect_texture = {});
  static int CaptureAndAppend(
      const UWorld &world, const BlockRayHit &hit,
      const BlockGpuTextureInspector &inspect_texture = {});
  static int GetSampleCount();
};

} // namespace cutum

#endif
