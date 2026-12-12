#pragma once
#include "Core/Jobs/PipelineAdmission.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include <algorithm>
#include <memory>

namespace cutum
{
struct MeshGpuPacketBudget
{
  static constexpr size_t Minimum(size_t packet)
  {
    return packet + UGpuMeshSlotAllocator::kBytesPerSlot;
  }

  static std::unique_ptr<UPipelineCreditGuard> Reserve(size_t bytes)
  {
    if (!bytes || !UPipelineAdmission::Get().TryAcquireGpuPendingBytes(bytes))
      return {};
    // The guard itself can fail to allocate after admission. Own the
    // reservation on the stack until the packet can take it.
    UPipelineCreditGuard held(PipelineCreditKind::Gpu, bytes, true);
    return std::make_unique<UPipelineCreditGuard>(std::move(held));
  }

  static constexpr int RingLimit(int request)
  {
    return std::clamp(request, 0, UGpuMeshPipeline::kReadbackRing);
  }
};
}
