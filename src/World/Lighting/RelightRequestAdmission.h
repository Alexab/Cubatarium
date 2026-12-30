#pragma once
#include "World/Lighting/RelightCaptureInputDomain.h"
#include <cstdint>
#include <memory>
#include <optional>

namespace cutum
{
class UWorld;
class UAsyncRelightBuilder;

/// Immutable provenance of one world admission event. The limit belongs to
/// that producer gate, not to generic builders or a census of retained jobs.
/// Consumers must also prove actual queue membership, current owner/context
/// and the complete predecessor/transfer union before qualifying storage.
class RelightRequestAdmission
{
public:
  enum class Path : uint8_t { Generic, NewWorld, DeferredSuccessor, ReturnedSuccessor };
  bool Known() const noexcept
  {
    return World && Builder && !Clock.expired() && RootId && JobId &&
        RootId<=JobId && Epoch && Epoch!=UINT64_MAX && Limit &&
        Limit!=UINT64_MAX && Kind!=Path::Generic &&
        ((Kind==Path::NewWorld && !PredecessorId && RootId==JobId) ||
         (Kind!=Path::NewWorld && PredecessorId>=RootId && PredecessorId<JobId));
  }
  bool Matches(const void *world,const void *builder,
               const std::weak_ptr<const uint64_t> &clock,
               uint64_t world_epoch,uint64_t job_id) const noexcept
  {
    return Known() && World==world && Builder==builder && WorldEpoch==world_epoch &&
        JobId==job_id && !Clock.owner_before(clock) && !clock.owner_before(Clock);
  }
  std::optional<uint64_t> WorldAdmissionLimit() const noexcept
  {return Known()?std::optional<uint64_t>(Limit):std::nullopt;}
  uint64_t RootJobId() const noexcept {return RootId;}
  uint64_t CurrentJobId() const noexcept {return JobId;}
  uint64_t PredecessorJobId() const noexcept {return PredecessorId;}
  uint64_t BuilderEpoch() const noexcept {return Epoch;}
  Path EntryPath() const noexcept {return Kind;}

  // Same-call use on an immutable owner member only. A changed world
  // profile requires a fresh capture plan on the next submission.
  const RelightCaptureInputDomain *InputFor(const WorldVerticalProfile &profile) const noexcept
  {
    return Known() && Input.known && profile.MinY == MinY && profile.MaxY == MaxY
        ? &Input : nullptr;
  }

private:
  friend class RelightQueueInputs;
  RelightCaptureInputDomain Input;
  int MinY{}, MaxY{};
  friend class UWorld;
  friend class UAsyncRelightDriver;
  const void *World{},*Builder{};
  std::weak_ptr<const uint64_t> Clock;
  uint64_t RootId{},JobId{},PredecessorId{},WorldEpoch{},Epoch{},Limit{};
  Path Kind{Path::Generic};
};
} // namespace cutum
