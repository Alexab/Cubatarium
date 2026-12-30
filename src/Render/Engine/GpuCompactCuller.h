#pragma once

#include "Render/Camera/Frustum.h"
#include "Render/Engine/GreedyGpuBackend.h"
#include <functional>
#include <glm/glm.hpp>

typedef unsigned int GLuint;

namespace cutum
{

class TerrainGpuBufferCensus;
class UMdiCullDiagnostics;

/// Owns the GPU compute frustum culler (AABB / sphere compute shader, frustum
/// UBO, stats SSBO) and CPU frustum / fail-open fallback for MDI draw passes.
class UGpuCompactCuller
{
public:
  ~UGpuCompactCuller();

  void DestroyGpuResources();
  void InspectGpuBuffers(TerrainGpuBufferCensus &out) const;

  void ApplyFrustumInstanceCull(GreedyGpuPassCache &cache,
                                const Frustum &frustum,
                                const glm::vec3 &cameraPos,
                                float maxCullDistance,
                                bool horizontalDistance,
                                UMdiCullDiagnostics &diagnostics);

  bool ApplyGpuCompactCull(
      GreedyGpuPassCache &cache, const Frustum &frustum,
      const glm::vec3 &cameraPos, float maxCullDistance,
      bool horizontalDistance, int probePeriod, bool forceProbe,
      UMdiCullDiagnostics &diagnostics,
      const std::function<void(GreedyGpuPassCache &)> &rebuildIndirectTable);

  bool EnsureCullProgram();
  bool IsSphereMode() const { return CullProgramIsSphere_; }

  bool SyncCompactVisToCpu(GreedyGpuPassCache &cache);

private:
  GLuint CullProgram_{0};
  GLuint CullFrustumUbo_{0};
  GLuint CullStatsSsbo_{0};
  bool CullInitAttempted_{false};
  bool CullProgramIsSphere_{false};
};

} // namespace cutum
