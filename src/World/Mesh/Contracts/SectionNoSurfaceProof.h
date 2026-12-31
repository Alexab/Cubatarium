#pragma once

#include "World/Lighting/SectionRenderLightSnapshot.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace cutum
{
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
} // namespace cutum
