#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

namespace cutum
{
// Borrowed same-call source for the coarse relight retention guard only.
// Retry payloads,output sections and the index's inactive backing are separate.
struct ColumnRelightProducerSource
{
  const void *world{},*streaming{},*manager{},*builder{};
  std::weak_ptr<const uint64_t> clock;
  uint64_t input_revision{},frame{},streaming_revision{},submit_epoch{},next_id{};
  size_t work_limit{},reserved_predecessor{},completed_capacity{},completed_envelope{};
  unsigned covered{};
  bool owned_service{};
  bool Known() const noexcept
  {
    const auto work=(std::max)(work_limit,reserved_predecessor);
    return world&&streaming&&manager&&!clock.expired()&&owned_service&&covered==7&&
      frame!=UINT64_MAX&&streaming_revision&&streaming_revision!=UINT64_MAX&&next_id&&
      completed_envelope&&completed_envelope<SIZE_MAX&&
      (!builder||(submit_epoch&&completed_capacity&&completed_capacity<=completed_envelope))&&
      work<=SIZE_MAX-completed_envelope-1;
  }
  std::optional<size_t> ColumnsUpper() const noexcept
  {return Known()?std::optional<size_t>{(std::max)(work_limit,reserved_predecessor)+completed_envelope+1}:std::nullopt;}
  bool Same(const ColumnRelightProducerSource &s) const noexcept
  {
    return world==s.world&&streaming==s.streaming&&manager==s.manager&&builder==s.builder&&
      !clock.owner_before(s.clock)&&!s.clock.owner_before(clock)&&input_revision==s.input_revision&&
      frame==s.frame&&streaming_revision==s.streaming_revision&&submit_epoch==s.submit_epoch&&next_id==s.next_id&&
      work_limit==s.work_limit&&reserved_predecessor==s.reserved_predecessor&&
      completed_capacity==s.completed_capacity&&completed_envelope==s.completed_envelope&&covered==s.covered&&owned_service==s.owned_service;
  }
};
}
