#ifndef FLUIDSURFACEMAP_H
#define FLUIDSURFACEMAP_H

#include "Render/Engine/RenderFogSettings.h"
#include "Render/Engine/FluidMediumVolume.h"
#include "Gpu/GlIncludes.h"
#include "World/Chunks/ChunkManager.h"
#include <climits>
#include <cstdint>
#include <glm/glm.hpp>
#include <unordered_set>
#include <vector>

typedef unsigned int GLuint;

namespace cutum
{
namespace west_wet_packet { struct Probe; }

class IUWorldRenderReadModel;
class UBlockRegistry;
class UBlockWorld;
class UChunkMeshCache;
class UShaderProgram;

struct FluidSurfaceMapFrameStats
{
  double CpuMs{0.0};
  double GpuMs{0.0};
  int DirtyChunksProcessed{0};
  int DirtyChunksPending{0};
  bool FullRebuild{false};
};

class UFluidSurfaceMap
{
  friend struct west_wet_packet::Probe;
public:
  static constexpr float kNoSurfaceSentinel = URenderFogSettings::NoSurfaceSentinel;
  static constexpr int kMaxFluidShaderSlots = URenderFogSettings::MaxFluidShaderSlots;
  /// Baseline per-frame chunk patches; raised adaptively when backlog is large.
  static constexpr int kMaxChunkUpdatesPerFrame = 8;
  static constexpr int kMaxChunkUpdatesBurst = 32;
  /// When last wall exceeded this, use hitch budget (fewer chunks/frame).
  static constexpr double kWallThrottleMs = 40.0;
  static constexpr int kMaxChunkUpdatesHitch = 4;
  static constexpr int kMaxChunkUpdatesHitchBurst = 8;

  void EnsureGpuResources();
  void DestroyGpuResources();
  void InspectRenderImages(class RenderImageCensus &out) const;

  bool Update(UBlockWorld &world, UBlockRegistry &registry, UChunkMeshCache &cache,
              glm::ivec3 cameraBlockXZ, int scanHintY, uint64_t meshRevision,
              double lastWallMs = 0.0, bool cruise_throttle = false,
              bool enter_throttle = false, uint64_t streamingFrameEpoch = 0);

  void Bind(int surfaceYUnit, int fluidIndexUnit, int fluidBottomUnit) const;
  void AdvanceMedium(const UBlockWorld &world, const UBlockRegistry &registry,
                     UChunkMeshCache &cache, glm::ivec3 eye, uint64_t frameEpoch);
  void PrepareMedium(const UBlockWorld &world, const UBlockRegistry &registry,
                     const UChunkMeshCache &cache, glm::ivec3 eye, bool wanted);
  void BindMedium(const std::shared_ptr<UShaderProgram> &shader, bool allowed,
                  const IUWorldRenderReadModel *world) const;

  bool IsValid() const { return Valid; }
  glm::vec2 GetOriginBlockXZ() const { return OriginBlockXZ; }
  glm::vec2 GetInvSizeBlocks() const { return InvSizeBlocks; }
  int GetSizeBlocks() const { return SizeBlocks; }
  /// PERF holes diagnostic: surface height at one world block column.
  /// False when the texel is outside the window or the sentinel.
  bool SampleSurfaceWorld(glm::ivec2 world_block_xz, float &surface_y) const
  {
    if (SizeBlocks <= 0 || SurfaceStaging.empty())
    {
      return false;
    }
    const int lx = world_block_xz.x - WindowOriginBlock.x;
    const int lz = world_block_xz.y - WindowOriginBlock.y;
    if (lx < 0 || lz < 0 || lx >= SizeBlocks || lz >= SizeBlocks)
    {
      return false;
    }
    const float value = SurfaceStaging[static_cast<size_t>(
        lz * SizeBlocks + lx)];
    if (value <= URenderFogSettings::NoSurfaceSentinel + 1.0f)
    {
      return false;
    }
    surface_y = value;
    return true;
  }
  const FluidSurfaceMapFrameStats &GetLastFrameStats() const
  {
    return LastFrameStats;
  }
  void ClearLastFrameStats() { LastFrameStats = FluidSurfaceMapFrameStats{}; }

private:
  bool RefreshStaging(UBlockWorld &world, UBlockRegistry &registry,
                      UChunkMeshCache &cache, glm::ivec3 cameraBlockXZ,
                      int scanHintY, double lastWallMs, bool cruise_throttle,
                      bool enter_throttle, uint64_t streamingFrameEpoch);
  void UploadFullGpu();
  void UploadDirtyChunkGpu(glm::ivec3 groundChunk);
  void QueueGpuChunk(glm::ivec3 groundChunk);

  enum class MediumUpload { Success, Refused, Uncertain };
  MediumUpload UploadMediumPage();
  bool ClearMediumTag(glm::ivec3 page);
  void CollectMediumRetirement();
  FluidMediumVolume Medium;
  std::array<GLuint, 2> MediumHandles{}, MediumPrior{};
  GLsync MediumRetirementFence{};
  glm::ivec3 MediumExtent{0};
  int MediumTextureEdge{-1};
  bool MediumMode{false}, MediumQualified{false};

  int SizeBlocks{0};
  glm::ivec2 WindowOriginBlock{0};
  glm::vec2 OriginBlockXZ{0.0f};
  glm::vec2 InvSizeBlocks{0.0f};
  GLuint SurfaceYTex{0};
  GLuint FluidIndexTex{0};
  GLuint FluidBottomTex{0};
  bool Valid{false};
  int GpuSizeBlocks{0};
  glm::ivec2 LastCameraBlockXZ{INT32_MAX, INT32_MAX};
  uint64_t LastMeshRevision{0};
  bool NeedFullGpuUpload{false};
  std::vector<float> SurfaceStaging;
  std::vector<uint8_t> FluidIndexStaging;
  std::vector<float> FluidBottomStaging;
  std::unordered_set<glm::ivec3, IVec3Hash> PendingGpuGroundChunks;
  std::vector<glm::ivec3> PendingRebuildGroundChunks;
  int PendingRebuildScanHintY{0};
  /// FZ2-R5: incremental cold window seed (multi-frame queue fill).
  int ColdSeedCx_{INT32_MAX};
  int ColdSeedCz_{INT32_MAX};
  int ColdSeedRenderDist_{0};
  int ColdSeedGz_{INT32_MAX};
  int ColdSeedGx_{INT32_MAX};
  FluidSurfaceMapFrameStats LastFrameStats{};
};

} // namespace cutum

#endif
