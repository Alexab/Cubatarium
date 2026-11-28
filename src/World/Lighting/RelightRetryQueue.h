#pragma once

#include "World/Lighting/ChunkRelightSnapshot.h"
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
  void Append(std::vector<RelightJobSpec> jobs)
  {
    for (auto &job : jobs) Jobs.push_back(std::move(job));
  }
  void Append(std::list<RelightJobSpec> &jobs) noexcept
  {
    Jobs.splice(Jobs.end(), jobs);
  }
  void Suspend() { Suspended = true; }
  void Resume() { Suspended = false; }
  void Clear() { Jobs.clear(); }
  bool Empty() const { return Jobs.empty(); }
  bool IsSuspended() const { return Suspended; }
  size_t Size() const { return Jobs.size(); }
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
  template <typename Submit> void Drain(size_t limit, Submit submit)
  {
    if (Suspended) return;
    while (limit-- && !Jobs.empty())
    {
      // The callback may throw or reject admission; retain the original then.
      if (!submit(Jobs.front())) break;
      Jobs.pop_front();
    }
  }
private:
  bool Suspended{false};
  std::list<RelightJobSpec> Jobs;
};
}
