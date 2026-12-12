#pragma once
#include "World/Persistence/ColumnCountAdmissionState.h"
#include <cstdint>
#include <memory>
#include <optional>

namespace cutum
{
using DeferredColumnAdmissionState=ColumnCountAdmissionState;

struct DeferredColumnAdmissionSource
{
  const void *world{},*persistence{};
  std::weak_ptr<const uint64_t> clock;
  uint64_t input_revision{},frame{},folder_revision{},revision{},upper{UINT64_MAX};
  bool bound{};
  std::optional<uint64_t> ColumnsUpper() const noexcept
  {
    return bound&&world&&persistence&&!clock.expired()&&frame!=UINT64_MAX&&
        folder_revision!=UINT64_MAX&&revision&&revision!=UINT64_MAX&&upper!=UINT64_MAX?
        std::optional<uint64_t>{upper}:std::nullopt;
  }
  bool Same(const DeferredColumnAdmissionSource &s) const noexcept
  {
    return world==s.world&&persistence==s.persistence&&!clock.owner_before(s.clock)&&
        !s.clock.owner_before(clock)&&input_revision==s.input_revision&&frame==s.frame&&
        folder_revision==s.folder_revision&&revision==s.revision&&upper==s.upper&&bound==s.bound;
  }
};
}
