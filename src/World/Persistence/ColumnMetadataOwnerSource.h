#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>

namespace cutum
{
enum class ColumnMetadataOwnerCell : unsigned { Read, SaveBatch, SaveVeto, Deferred, Fifo, Visible, Count };

// Borrowed same-call classification of actual metadata guards. Lane counts
// describe current owners;they are not producer ceilings or a global N bound.
// Marker presence is separate from the work owner that protects the marker.
struct ColumnMetadataOwnerSource
{
  const void *world{},*persistence{},*storage{};
  std::weak_ptr<const uint64_t> clock;
  glm::ivec3 ground{0};
  uint64_t input_revision{},frame{},folder_revision{},storage_identity{},storage_revision{};
  std::array<size_t,6> lanes{};
  std::array<size_t,3> markers{}; // actual entries,columns,requested bytes
  size_t fifo_entries{};
  unsigned covered{},owners{},marker_kinds{};
  bool owned_service{},block_origin_representable{},save_veto_provenance_known{};
  bool Known() const noexcept
  {
    return world&&persistence&&storage&&!clock.expired()&&owned_service&&block_origin_representable&&
      save_veto_provenance_known&&covered==63&&!(owners&~covered)&&!(marker_kinds&~15u)&&
      frame!=UINT64_MAX&&folder_revision!=UINT64_MAX;
  }
  bool MustRetain() const noexcept { return !Known()||owners!=0; }
  bool Same(const ColumnMetadataOwnerSource &s) const noexcept
  {
    return world==s.world&&persistence==s.persistence&&storage==s.storage&&
      !clock.owner_before(s.clock)&&!s.clock.owner_before(clock)&&ground==s.ground&&
      input_revision==s.input_revision&&frame==s.frame&&folder_revision==s.folder_revision&&
      storage_identity==s.storage_identity&&storage_revision==s.storage_revision&&
      lanes==s.lanes&&markers==s.markers&&fifo_entries==s.fifo_entries&&covered==s.covered&&
      owners==s.owners&&marker_kinds==s.marker_kinds&&owned_service==s.owned_service&&
      block_origin_representable==s.block_origin_representable&&save_veto_provenance_known==s.save_veto_provenance_known;
  }
};
}
