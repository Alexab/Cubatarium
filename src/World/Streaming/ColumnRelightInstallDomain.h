#pragma once
#include "World/Streaming/ColumnStreamingDriver.h"
#include "World/Streaming/ColumnRelitRecordDomain.h"
#include "World/Streaming/ColumnRelightProducerSource.h"
#include "World/Lighting/RelightQueueInputs.h"

namespace cutum
{
class UWorld;
struct RelightComputeResult;

// One main-thread drain, including jobs already returned and retry transfers.
// Any new independent admission requires another read before the next drain.
struct ColumnRelightInstallDomain
{
  using Input = RelightCaptureInputDomain;
  ColumnRecordBirthSource predecessor;
  ColumnRelightProducerSource producer;
  RelightOwnerInputs owners;
  uint64_t mesh_epoch{}, request_limit{};

  template<class Drain>
  static void ForEntry(Drain &&drain)
  {
    for (int pass = 0; pass < ColumnStreamingDriver::EntryPasses; ++pass) drain();
  }

  static constexpr int ApplyCap(int requested, bool moving, int missing)
  {
    return std::max(requested, moving && missing >= 20 ? 3 : 0);
  }
  static constexpr int Earned(int earned, int cap)
  {
    return int(std::min<int64_t>(int64_t(earned) + 1, cap));
  }
  static constexpr int Ready(size_t completed, bool returned)
  {
    return int(std::min(completed, size_t(INT_MAX - int(returned)))) + int(returned);
  }

  static ColumnRelightInstallDomain Read(const UWorld &world);
  bool Same(const ColumnRelightInstallDomain &other) const noexcept
  {
    return producer.Known() && producer.Same(other.producer) &&
           predecessor.Same(other.predecessor) && mesh_epoch == other.mesh_epoch &&
           request_limit == other.request_limit &&
           Equal(owners.obligations, other.owners.obligations) &&
           Equal(owners.completed, other.owners.completed) && Equal(owners.workers, other.owners.workers);
  }

  struct Limits
  {
    uint64_t examined{}, targets{}, positions{}, boundary{}, frontier{};
    uint64_t calls{}, keys{}, nodes{}, bytes{};
  };
  std::optional<Limits> Upper(const UWorld &world, int cap) const;

private:
  std::optional<Limits> Price(const UColumnRecordStore &store, int cap) const noexcept
  {
    const auto before = predecessor.TypedNodesUpper();
    if (!before || !store.IsBirthSourceCurrent(predecessor) || !producer.Known() ||
        producer.world != predecessor.world || producer.manager != predecessor.manager ||
        producer.input_revision != predecessor.input_revision || producer.frame != predecessor.frame ||
        producer.clock.owner_before(predecessor.clock) || predecessor.clock.owner_before(producer.clock) ||
        mesh_epoch == UINT64_MAX || !request_limit || request_limit == UINT64_MAX ||
        owners.obligations.Count() > request_limit || !owners.PhysicalUpper().Upper())
      return std::nullopt;
    // Completed and active can refer to the same job. Include both to allow
    // a completion with no longer active work. A retry preserves its input.
    auto requests = owners.obligations;
    requests.Join(owners.completed);
    const auto input = requests.Upper();
    if (!input) return std::nullopt;
    const auto attempts = requests.Count() ? uint64_t(std::max(0, cap)) : 0;
    return Project(store, *input, attempts);
  }

public:
  static std::optional<Limits> Project(const UColumnRecordStore &store, const Input &input,
                                       uint64_t attempts) noexcept
  {
    const auto before = store.ReadBirthSource().TypedNodesUpper();
    if (!input.known || !before || attempts > INT_MAX) return std::nullopt;
    // Changed sections come from the result once. Both stale and first-mesh
    // additions are deduplicated against that list. Orphan/no-delta grounds
    // are covered by the finalizing planner envelope.
    const auto batch = ColumnRelitRecordDomain::Project(store, input.targets,
        input.positions, true, false, true);
    if (!batch) return std::nullopt;
    Limits out;
    out.examined = attempts;
    uint64_t extra{}, calls{}, keys{};
    // Each output can renew pending lighting. Also allow a pending notice
    // for every face dependency and every unfinished frontier source.
    if (!Input::Multiply(input.targets, attempts, out.targets) ||
        !Input::Multiply(input.positions, attempts, out.positions) ||
        !Input::Multiply(out.targets, 6, out.boundary) ||
        !Input::Add(out.targets, out.boundary, extra) ||
        !Input::Add(extra, out.positions, extra) ||
        !Input::Multiply(batch->keys, attempts, keys) ||
        !Input::Multiply(batch->calls, attempts, calls) ||
        !Input::Add(keys, extra, out.keys) ||
        !Input::Multiply(extra, 3, extra) || !Input::Add(calls, extra, out.calls) ||
        !Input::Add(*before, out.keys, out.nodes) ||
        !Input::Multiply(out.nodes + 1, store.ReadBirthSource().node_request_bytes, out.bytes))
      return std::nullopt;
    out.frontier = out.positions;
    return out;
  }

  // Optional verification of the actual immutable owner before validation,
  // then of the input lists before the planner can create any records.
  struct Witness
  {
    const UWorld *world{};
    const ColumnRelightInstallDomain *source{};
    uint64_t examined{}, rejected{}, plans{}, outputs{}, grounds{}, max_chunks{}, max_sources{};
    bool valid{true};
    void Examine(const UWorld &owner, const RelightComputeResult &result) noexcept;
    void Plan(size_t chunks, size_t sources) noexcept
    {
      ++plans;
      valid &= chunks <= max_chunks && sources == max_sources;
    }
  };
  inline static thread_local Witness *observer{};
  struct Scope
  {
    Witness *prior = observer;
    explicit Scope(Witness &w) { observer = &w; }
    ~Scope() { observer = prior; }
    Scope(const Scope &) = delete;
  };

private:
  static bool Equal(const RelightInputTotals &left, const RelightInputTotals &right) noexcept
  {
    const auto a = left.Upper(), b = right.Upper();
    return a && b && left.Count() == right.Count() &&
           a->positions == b->positions && a->targets == b->targets &&
           a->air == b->air && a->samples == b->samples && a->columns == b->columns &&
           a->explicit_sections == b->explicit_sections &&
           a->immediate_reads == b->immediate_reads && a->all_reads == b->all_reads;
  }
};
}
