#pragma once

#include "Render/Mesh/GpuStagingSlotKey.h"
#include "World/Math/BlockTypes.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <vector>

namespace cutum
{
class SectionRenderLightBinding;

struct GpuBlockDrawRange
{
  BlockId blockId{BLOCK_AIR};
  uint32_t quadOffset{0};
  uint32_t quadCount{0};
  bool Transparent{false};
  bool AlphaCutout{false};
};

struct GpuPackedChunkRef
{
  glm::ivec3 chunkCoord{0};
  int slotIndex{-1};
  std::vector<GpuBlockDrawRange> blockRanges;
  std::shared_ptr<SectionRenderLightBinding> renderLightBinding;
};

struct GpuMeshProcessResult
{
  bool success{false};
  // Retried publication delivers the expiry notification once per candidate.
  bool expiredLitFaceDebtDelivered{false};
  int slotIndex{-1};
  GpuStagingSlotKey slotKey;
  uint32_t quadCount{0};
  bool transparent{false};
  /// At least one non-bottom face quad has zero sky and block light.
  bool hasFullyDarkFace{false};
  /// At least one non-bottom face quad has a nonzero light value.
  bool hasLitDrawableFace{false};
  /// This packed mesh is a temporary first-mesh preview while light settles.
  bool provisionalLightPreview{false};
  std::vector<GpuBlockDrawRange> blockRanges;
};

} // namespace cutum
