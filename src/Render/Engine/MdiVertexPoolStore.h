#pragma once

#include "Render/Camera/Frustum.h"
#include "Render/Engine/CpuStagingGpuStore.h"
#include "Render/Engine/GpuCompactCuller.h"
#include "Render/Engine/MdiCullDiagnostics.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

typedef unsigned int GLuint;

namespace cutum
{

/// MDI-capable store: same upload as staging, DrawIndirect submit helper.
class UMdiVertexPoolStore final : public UCpuStagingGpuStore
{
public:
  explicit UMdiVertexPoolStore(bool allow_base_instance = true)
      : AllowBaseInstance(allow_base_instance)
  {
  }
  ~UMdiVertexPoolStore() override;

  const char *BackendName() const override { return "mdi_vertex_pool"; }

  bool SupportsMultiDrawIndirect() const override { return true; }
  bool SupportsDrawLightRows() const override;
  void InspectGpuBuffers(class TerrainGpuBufferCensus &out) const;

  uint64_t LastSubmitDrawCmds() const override { return LastDrawCmds; }

  size_t BuildIndirectCommands(const GreedyGpuPassCache &cache,
                               std::vector<DrawElementsIndirectCommand> &out);

  size_t BuildIndirectCommandsRange(
      const GreedyGpuPassCache &cache, size_t begin, size_t end,
      std::vector<DrawElementsIndirectCommand> &out) override;

  bool SubmitIndirectCommands(
      const std::vector<DrawElementsIndirectCommand> &cmds) override;

  bool SubmitIndirectCommandsGpuRange(const GreedyGpuPassCache &cache,
                                      size_t begin, size_t end) override;

  bool TrySubmitMultiDraw(const GreedyGpuPassCache &cache) override;

  void RefreshPassRefs(GreedyGpuPassCache &cache,
                       const UChunkMeshCache &meshCache,
                       const std::vector<GreedyBatchRef> &refs,
                       uint64_t mesh_revision, uint64_t cull_revision,
                       uint64_t sort_revision,
                       bool consume_dirty = true) override;

  /// CPU frustum -> drawInstanceCount (fallback).
  void ApplyFrustumInstanceCull(GreedyGpuPassCache &cache,
                                const Frustum &frustum,
                                const glm::vec3 &camera_pos,
                                float max_cull_distance,
                                bool horizontal_distance = false);

  /// P2: GPU compact writes instanceCount into 1:1 IndirectCmdsBuffer.
  bool ApplyGpuCompactCull(GreedyGpuPassCache &cache, const Frustum &frustum,
                           const glm::vec3 &camera_pos,
                           float max_cull_distance,
                           bool horizontal_distance = false,
                           int probe_period = 6, bool force_probe = false);

  /// Lazy readback of compact vis for DrawElementsBaseVertex fallback.
  bool SyncCompactVisToCpu(GreedyGpuPassCache &cache);

  void *MapBucket(MeshGpuBucketHandle handle, size_t bytes) override;
  void UnmapBucket(MeshGpuBucketHandle handle) override;
  void FlipBucketOwnership(MeshGpuBucketHandle handle) override;

  uint64_t GetMappedUploadFrames() const { return MappedUploadFrames; }
  uint64_t LastCullOpaqueTotal() const
  {
    return CullDiagnostics_.LastCullOpaqueTotal;
  }
  uint64_t LastCullOpaqueOn() const
  {
    return CullDiagnostics_.LastCullOpaqueOn;
  }
  uint64_t LastCpuAabbWouldOn() const
  {
    return CullDiagnostics_.LastCpuAabbWouldOn;
  }
  double LastCullSubmitCpuMs() const
  {
    return CullDiagnostics_.LastCullSubmitCpuMs;
  }
  double LastCullTotalMs() const { return CullDiagnostics_.LastCullTotalMs; }
  double LastCullAabbProbeCpuMs() const
  {
    return CullDiagnostics_.LastCullAabbProbeCpuMs;
  }
  double LastCullFallbackCpuMs() const
  {
    return CullDiagnostics_.LastCullFallbackCpuMs;
  }
  double LastCullSetupCpuMs() const
  {
    return CullDiagnostics_.LastCullSetupCpuMs;
  }
  double LastCullQueryPollCpuMs() const
  {
    return CullDiagnostics_.LastCullQueryPollCpuMs;
  }
  double LastCullPostSubmitCpuMs() const
  {
    return CullDiagnostics_.LastCullPostSubmitCpuMs;
  }
  double LastCullStatsPollCpuMs() const
  {
    return CullDiagnostics_.LastCullStatsPollCpuMs;
  }
  double LastCullStatsFencePollCpuMs() const
  {
    return CullDiagnostics_.LastCullStatsFencePollCpuMs;
  }
  double LastCullStatsBufferReadCpuMs() const
  {
    return CullDiagnostics_.LastCullStatsBufferReadCpuMs;
  }
  double LastCullStatsArmCpuMs() const
  {
    return CullDiagnostics_.LastCullStatsArmCpuMs;
  }
  double LastCullBatchStateCpuMs() const
  {
    return CullDiagnostics_.LastCullBatchStateCpuMs;
  }
  double LastCullPostSubmitOtherCpuMs() const
  {
    return CullDiagnostics_.LastCullPostSubmitOtherCpuMs;
  }
  double LastCullGpuExecMs() const
  {
    return CullDiagnostics_.LastCullGpuExecMs();
  }
  bool CullGpuTimingAvailable() const
  {
    return CullDiagnostics_.CullGpuTimingAvailable();
  }

  void SetCullStatsReadbackEnabled(bool enabled)
  {
    CullDiagnostics_.SetCullStatsReadbackEnabled(enabled);
  }

private:
  friend struct MdiVertexPoolStoreDriverTestAccess;
  void RebuildIndirectCmdTable(GreedyGpuPassCache &cache);

  bool AllowBaseInstance{true};
  GLuint IndirectBuffer{0};
  size_t IndirectCapacityBytes{0};
  uint64_t LastDrawCmds{0};
  uint64_t MappedUploadFrames{0};

  UMdiCullDiagnostics CullDiagnostics_{};
  UGpuCompactCuller Culler_{};

  std::vector<uint8_t> StagingScratch;
  MeshGpuBucketHandle MappedHandle{};
  GLuint MappedVbo{0};
  size_t MappedVboCapacity{0};
  void *MappedPtr{nullptr};
};

} // namespace cutum
