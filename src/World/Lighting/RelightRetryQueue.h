#pragma once

#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/RelightQueueInputs.h"
#include <algorithm>
#include <list>

namespace cutum
{
/// A new attempt can use an existing deferred request only when it carries
/// the same band, channels, outputs and handoff flags. The owner keeps its ID.
inline bool ContainsColumnRelightRequest(const std::list<RelightJobSpec> &jobs,
                                         const RelightJobSpec &request)
{
  return request.column_center_only && std::any_of(jobs.begin(), jobs.end(),
      [&](const RelightJobSpec &job) {
        return job.column_center_only &&
            job.min_world_y == request.min_world_y && job.max_world_y == request.max_world_y &&
            job.include_skylight == request.include_skylight &&
            job.include_block_light == request.include_block_light &&
            job.finalize_pending_gate == request.finalize_pending_gate &&
            job.visible_draw_gate_repair == request.visible_draw_gate_repair &&
            job.include_known_air_outputs == request.include_known_air_outputs &&
            job.follows_terrain_column_lifetime == request.follows_terrain_column_lifetime &&
            job.frontier_iterations == request.frontier_iterations &&
            job.block_positions == request.block_positions &&
            job.known_air_output_sections == request.known_air_output_sections &&
            job.light_sample_output_sections == request.light_sample_output_sections;
      });
}

/// Main-thread owner of exact obligations while workers are stopped.
class RelightRetryQueue
{
public:
  RelightRetryQueue() = default;
  RelightRetryQueue(const RelightRetryQueue &) = delete;
  RelightRetryQueue &operator=(const RelightRetryQueue &) = delete;

  void Append(std::vector<RelightJobSpec> jobs)
  {
    for (auto &job : jobs)
    {
      job.Admission = {};
      AppendOwned(std::move(job));
    }
  }
  void Append(std::list<RelightJobSpec> &jobs) noexcept
  {
    RelightQueueInputs incoming;
    for (auto &job : jobs)
    {
      job.Admission = {};
      incoming.Retain(job.GetAdmission());
    }
    AppendOwned(jobs, incoming);
  }
  void Suspend() { Suspended = true; }
  void Resume() { Suspended = false; }
  void Clear()
  {
    NextToInspect = Jobs.end();
    Uninspected = 0;
    Jobs.clear();
    Inputs = {};
  }
  uint64_t FrontJobId() const noexcept { return Jobs.empty() ? 0 : Jobs.front().job_id; }
  bool Empty() const { return Jobs.empty(); }
  bool IsSuspended() const { return Suspended; }
  size_t Size() const { return Jobs.size(); }
  // Borrow only immutable members. A packet must recheck membership before
  // dereferencing a pointer retained across a queue transfer or retirement.
  const RelightJobSpec *FindJob(uint64_t id) const noexcept
  {
    if(!id)return nullptr;
    for(const auto &job:Jobs)if(job.job_id==id)return &job;
    return nullptr;
  }
  bool ContainsColumnRequest(const RelightJobSpec &request) const
  {
    return ContainsColumnRelightRequest(Jobs, request);
  }
  NameStorageEnvelope InspectStorage() const noexcept
  {
    StlSourceStorage storage;
    storage.List(Jobs);
    for (const auto &job : Jobs)
      job.AddBackingStorage(storage);
    return storage.bytes;
  }
  struct Retirement
  {
    size_t visited{0};
    size_t retired{0};
  };
  template <typename Unowned> Retirement RetireTerrainColumns(size_t limit, Unowned unowned)
  {
    Retirement result;
    if (Suspended || !limit || Jobs.empty()) return result;
    // Finish the current pass over its original entries, even if jobs keep
    // arriving. The inspection cursor never changes their submission order.
    if (!Uninspected)
    {
      NextToInspect = Jobs.begin();
      Uninspected = Jobs.size();
    }
    while (result.visited < limit && Uninspected)
    {
      const auto job = NextToInspect;
      const bool retire = job->follows_terrain_column_lifetime && unowned(*job);
      ++NextToInspect;
      --Uninspected;
      ++result.visited;
      if (retire)
      {
        Inputs.Release(job->GetAdmission());
        Jobs.erase(job);
        ++result.retired;
      }
    }
    return result;
  }
  template <typename Submit> void Drain(size_t limit, Submit submit)
  {
    if (Suspended || !limit || Jobs.empty()) return;
    DrainAt(limit, RelightRetryTiming::Clock::now(), submit);
  }
  template <typename Submit>
  void DrainAt(size_t limit, RelightRetryTiming::Clock::time_point now, Submit &&submit)
  {
    if (Suspended) return;
    // A sleeping retry cannot block ready jobs. Track the original retirement
    // window independently of appended work while removing from its middle.
    size_t window = 0;
    for (auto it = Jobs.begin(); limit && it != Jobs.end(); )
    {
      const auto job = it++;
      if (Uninspected && job == NextToInspect) window = Uninspected;
      const bool pending_inspection = window != 0;
      if (pending_inspection) --window;
      if (job->retry_timing.not_before > now) continue;
      // The callback may throw or reject admission; retain the original then.
      if (!submit(static_cast<const RelightJobSpec &>(*job))) break;
      if (pending_inspection)
      {
        if (job == NextToInspect) NextToInspect = it;
        --Uninspected;
      }
      Inputs.Release(job->GetAdmission());
      Jobs.erase(job);
      --limit;
    }
  }
private:
  friend class UAsyncRelightBuilder;
  friend class UAsyncRelightDriver;
  friend class UWorld;
  RelightQueueInputs Inputs;
  void AppendOwned(RelightJobSpec &&job)
  {
    auto next = Inputs;
    next.Retain(job.GetAdmission());
    Jobs.push_back(std::move(job));
    Inputs = next;
  }
  void AppendOwned(std::list<RelightJobSpec> &jobs, RelightQueueInputs &incoming) noexcept
  {
    Inputs.TransferFrom(incoming);
    Jobs.splice(Jobs.end(), jobs);
  }
  bool Suspended{false};
  std::list<RelightJobSpec> Jobs;
  std::list<RelightJobSpec>::iterator NextToInspect{Jobs.end()};
  size_t Uninspected{0};
};
}
