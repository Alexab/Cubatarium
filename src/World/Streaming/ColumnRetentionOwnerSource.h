#pragma once
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include "World/Streaming/ColumnInterestDomain.h"

namespace cutum
{
enum class ColumnRetentionOwnerCell : unsigned { Interest, Terrain, Generation, Relight, Io, Count };

// Same-call classification of the five coarse retirement guards. Metadata,
// retries,flow intent and boundary producer bounds remain separate sources.
// This fixed borrowed value is neither a numeric domain bound nor a lease.
struct ColumnRetentionOwnerSource
{
  const void *world{},*streaming{},*manager{},*persistence{};
  std::weak_ptr<const uint64_t> clock;
  glm::ivec2 column{0};glm::ivec3 focus{0};int radius{};
  uint64_t input_revision{},frame{},streaming_revision{};
  unsigned covered{},owners{};
  bool owned_service{};
  bool Known() const noexcept
  {return world&&streaming&&manager&&persistence&&!clock.expired()&&owned_service&&covered==31&&!(owners&~covered)&&
    frame!=UINT64_MAX&&streaming_revision&&streaming_revision!=UINT64_MAX;}
  bool MustRetain() const noexcept {return !Known()||owners!=0;}
  // Valid only for this borrowed source's focus/radius. Consumers still bind
  // it to the actual world/frame with IsColumnRetentionOwnerSourceCurrent.
  // Other coarse owners require their own producer ceilings.
  std::optional<uint64_t> InterestColumnsUpper() const noexcept
  {return Known()?ColumnInterestDomain::Read(focus,radius).ColumnsUpper():std::nullopt;}
  bool Same(const ColumnRetentionOwnerSource &s) const noexcept
  {
    return world==s.world&&streaming==s.streaming&&manager==s.manager&&persistence==s.persistence&&
      !clock.owner_before(s.clock)&&!s.clock.owner_before(clock)&&column==s.column&&focus==s.focus&&radius==s.radius&&
      input_revision==s.input_revision&&frame==s.frame&&streaming_revision==s.streaming_revision&&
      covered==s.covered&&owners==s.owners&&owned_service==s.owned_service;
  }
};
}
