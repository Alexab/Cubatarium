#ifndef GREEDYMESHER_H
#define GREEDYMESHER_H

#include "World/Lighting/SectionRenderLightSnapshot.h"
#include "World/Math/BlockTypes.h"
#include <atomic>
#include <utility>
#include <glm/glm.hpp>
#include <optional>
#include <vector>

namespace cutum
{

class UBlockRegistry;
class UBlockWorld;
struct BlockDefinitionCatalog;
struct ChunkMeshSnapshot;

struct GreedyQuad
{
  int axis;
  int slice;
  int u;
  int v;
  int width;
  int height;
  BlockId Id;
  int faceSign;
  uint8_t LightPacked{0};
  uint8_t FluidPacked{0};
  /// 0 = not a fluid surface cell. 1 = surface cell with a real packed
  /// fluid state (height from FluidCellHeight). 2 = surface cell whose
  /// fluid state packs to 0 (legacy source without a Kind) — assume the
  /// source 7/8 height. Minecraft-style truncated surface (W4/TD-FL-012).
  uint8_t FluidSurface{0};
};

/// Only the mesher can certify absence of all supported draw geometry.
/// Historical evidence is usable only while its exact geometry inputs match.
class SectionNoSurfaceProof
{
public:
  // Count catalog-bearing value objects, including copies in callbacks.
  // Shared handles and moved-from values do not own another catalog slot.
  // Read only at stable publication boundaries. A changed revision requires
  // a fresh projection even if a replacement kept the same count.
  struct OwnerSnapshot
  {
    size_t slots;
    uint64_t revision;
    bool Current() const noexcept
    {
      return revision!=UINT64_MAX && slots==Live.load() && revision==Revision.load();
    }
  };
  static OwnerSnapshot Owners() noexcept
  {
    const auto revision=Revision.load();
    return {Live.load(),revision};
  }
  SectionNoSurfaceProof(const SectionNoSurfaceProof &other) noexcept
      : SectionNoSurfaceProof(other.Geometry) {}
  SectionNoSurfaceProof(SectionNoSurfaceProof &&other) noexcept
      : Geometry(std::move(other.Geometry))
  {
    if (Geometry.catalog) Changed();
  }
  SectionNoSurfaceProof &operator=(SectionNoSurfaceProof other) noexcept
  {
    std::swap(Geometry,other.Geometry);
    Changed();
    return *this;
  }
  ~SectionNoSurfaceProof()
  {
    if (Geometry.catalog)
    {
      Geometry.catalog.reset();
      --Live;
      Changed();
    }
  }
  template<class Inspector> void InspectCatalogRoots(Inspector &out) const
  {out.Geometry(Geometry);}
  bool Matches(const SectionGeometryRenderInputs &inputs) const
  {
    return Geometry.Matches(inputs);
  }

private:
  friend class UGreedyMesher;
  explicit SectionNoSurfaceProof(SectionGeometryRenderInputs inputs)
      : Geometry(std::move(inputs))
  {
    if (Geometry.catalog)
    {
      ++Live;
      Changed();
    }
  }
  static void Changed() noexcept
  {
    auto revision=Revision.load();
    while (revision!=UINT64_MAX && !Revision.compare_exchange_weak(revision,revision+1)) {}
  }
  static inline std::atomic<size_t> Live{};
  static inline std::atomic<uint64_t> Revision{};
  SectionGeometryRenderInputs Geometry;
};

class UGreedyMesher
{
public:
  /// Conservative: unknown data/materials, sprites and fluids cannot certify
  /// NoSurface. Does not read light, allocate GPU memory, or publish a mesh.
  static std::optional<SectionNoSurfaceProof>
  CaptureNoSurface(const UBlockWorld &world, glm::ivec3 coord,
                   UBlockRegistry &registry,
                   std::shared_ptr<const BlockDefinitionCatalog> catalog);

  /// Optional `catalog`: when non-null, ALL face/liquid/movement decisions
  /// read the pinned catalog (Q4 WorkerCompute). Registry is fallback only.
  static std::vector<GreedyQuad> BuildChunkMesh(
      const UBlockWorld &world, glm::ivec3 chunkCoord, UBlockRegistry &registry,
      const BlockDefinitionCatalog *catalog = nullptr);
  static std::vector<GreedyQuad> BuildChunkMesh(
      const ChunkMeshSnapshot &snapshot, UBlockRegistry &registry,
      const BlockDefinitionCatalog *catalog = nullptr);
};

} // namespace cutum

#endif
