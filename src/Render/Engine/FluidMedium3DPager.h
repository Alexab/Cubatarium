#pragma once

#include "Gpu/GlIncludes.h"
#include "Render/Engine/FluidMediumVolume.h"
#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>

namespace cutum
{
namespace west_wet_packet
{
struct Probe;
}

class IUWorldRenderReadModel;
class RenderImageCensus;
class UBlockRegistry;
class UBlockWorld;
class UChunkMeshCache;
class UShaderProgram;

class UFluidMedium3DPager
{
  friend struct west_wet_packet::Probe;

public:
  static constexpr int kMaxTagClearsPerFrame = 8;

  void DestroyGpuResources();
  void InspectRenderImages(RenderImageCensus &out) const;

  void AdvanceMedium(const UBlockWorld &world, const UBlockRegistry &registry,
                     UChunkMeshCache &cache, glm::ivec3 eye,
                     uint64_t frameEpoch);
  void PrepareMedium(const UBlockWorld &world, const UBlockRegistry &registry,
                     const UChunkMeshCache &cache, glm::ivec3 eye, bool wanted);
  void BindMedium(const std::shared_ptr<UShaderProgram> &shader, bool allowed,
                  const IUWorldRenderReadModel *world) const;

private:
  enum class MediumUpload
  {
    Success,
    Refused,
    Uncertain
  };

  MediumUpload UploadMediumPage();
  bool ClearMediumTag(glm::ivec3 page);
  void CollectMediumRetirement();

  FluidMediumVolume Medium{};
  std::array<GLuint, 2> MediumHandles{};
  std::array<GLuint, 2> MediumPrior{};
  GLsync MediumRetirementFence{nullptr};
  glm::ivec3 MediumExtent{0};
  float MediumMaxWetLocalY{-1.0f};
  int MediumTextureEdge{-1};
  bool MediumMode{false};
  bool MediumQualified{false};
};

} // namespace cutum
