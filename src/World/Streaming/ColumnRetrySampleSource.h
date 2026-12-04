#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>

namespace cutum
{
enum class ColumnRetryOwnerCell : unsigned { ExplicitLifetime, EmptyInput, Coarse, Metadata, KnownAir, LightSample, Count };

// Borrowed same-call classification of an immutable actual retry member.
// Lease serial and current epoch/frame identify its sample-query context;
// this value neither owns a request nor grants a future sample lease/N bound.
struct ColumnRetrySampleSource
{
  const void *world{},*streaming{},*queue{},*job{},*mesh{},*demand{};
  std::weak_ptr<const uint64_t> clock;
  glm::ivec3 focus{0};int radius{};
  uint64_t job_id{},input_revision{},frame{},streaming_revision{},world_epoch{},lease_serial{};
  size_t retry_count{},positions{},air_outputs{},sample_outputs{};
  std::array<size_t,2> protected_outputs{};
  unsigned covered{},owners{};
  bool owned_service{},member{},empty{},suspended{},peers_known{};
  bool Known() const noexcept
  {
    if(!world||!streaming||!queue||!mesh||!demand||clock.expired()||!owned_service||!peers_known||
       frame==UINT64_MAX||!streaming_revision||streaming_revision==UINT64_MAX||!lease_serial)return false;
    if(empty)return !member&&!job&&!job_id&&!retry_count&&!covered&&!owners;
    return member&&job&&job_id&&job_id!=UINT64_MAX&&retry_count&&covered==63&&!(owners&~covered);
  }
  bool CanRetire() const noexcept {return Known()&&member&&!suspended&&!owners;}
  bool Same(const ColumnRetrySampleSource &s) const noexcept
  {
    return world==s.world&&streaming==s.streaming&&queue==s.queue&&job==s.job&&mesh==s.mesh&&demand==s.demand&&
      !clock.owner_before(s.clock)&&!s.clock.owner_before(clock)&&focus==s.focus&&radius==s.radius&&
      job_id==s.job_id&&input_revision==s.input_revision&&frame==s.frame&&streaming_revision==s.streaming_revision&&
      world_epoch==s.world_epoch&&lease_serial==s.lease_serial&&retry_count==s.retry_count&&positions==s.positions&&
      air_outputs==s.air_outputs&&sample_outputs==s.sample_outputs&&protected_outputs==s.protected_outputs&&
      covered==s.covered&&owners==s.owners&&owned_service==s.owned_service&&member==s.member&&empty==s.empty&&
      suspended==s.suspended&&peers_known==s.peers_known;
  }
};
}
