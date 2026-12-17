#pragma once

#include "Test/OrdinaryNewObservation.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include <array>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace cutum::light_sample_admission_fixture
{
using Json = nlohmann::json;
using Lease = ChunkRenderDemandRecord::LightSampleLease;
constexpr size_t WarmCount = 24;
constexpr uint64_t Epoch = 77, Frame = 100, Retain = 8, TargetIncarnation = 42;

inline glm::ivec3 Coord(size_t index) { return {4070 + static_cast<int>(index), 0, 5}; }

inline void Check(bool condition, const char *message)
{
  if (!condition)
    throw std::runtime_error(message);
}

inline bool SameLease(const Lease &a, const Lease &b)
{
  return a.id == b.id && a.through_frame == b.through_frame &&
         a.fresh_queued == b.fresh_queued && a.fresh_generation == b.fresh_generation;
}

struct ProfileResult
{
  size_t refusal_prefixes{}, successful_requests{}, fresh_visits{}, fair_visits{}, expired{};
};

inline ProfileResult Exercise(bool fresh)
{
  const auto target = Coord(WarmCount);
  const auto no_work = [](glm::ivec3) { return false; };
  ProfileResult result;
  constexpr size_t fixture_prefix_limit = 24;
  for (size_t prefix = 0; prefix < fixture_prefix_limit; ++prefix)
  {
    UChunkRenderDemandStore store;
    if (fresh)
      store.DrainLightSampleDemands(Epoch, Frame, 1, [](glm::ivec3) {}, no_work);
    std::array<Lease, WarmCount> older{};
    for (size_t i = 0; i < WarmCount; ++i)
    {
      const auto coord = Coord(i);
      store.RequestLightSample(coord, Epoch, Frame, Retain);
      older[i] = store.Find(coord)->light_sample_lease;
      Check(older[i].id && older[i].fresh_queued == fresh, "warm each real active queue lane");
    }
    store.BindIdentity(target, Epoch, TargetIncarnation);
    Check(store.GetLightSampleQueueSize() == WarmCount &&
              SameLease(store.Find(target)->light_sample_lease, {}),
          "start with older leases and a target geometry record without a light lease");

    bool refused = false;
    {
      observation::Scope allocation(prefix);
      try { store.RequestLightSample(target, Epoch, Frame, Retain); }
      catch (const std::bad_alloc &) { refused = true; }
    }
    const auto measured = observation::Snapshot();
    if (refused)
    {
      ++result.refusal_prefixes;
      const auto *untouched = store.Find(target);
      Check(measured.refusals == 1 && measured.attempts == prefix + 1 &&
                !measured.live && !measured.blocks && untouched &&
                untouched->world_epoch == Epoch && untouched->incarnation == TargetIncarnation &&
                SameLease(untouched->light_sample_lease, {}) &&
                !store.HasLightSampleDemand(target, Epoch, Frame) &&
                store.GetLightSampleQueueSize() == WarmCount,
            "each refused allocation rolls back the entire pending lease and all new queue backing");
      for (size_t i = 0; i < WarmCount; ++i)
      {
        const auto *retained = store.Find(Coord(i));
        Check(retained && SameLease(retained->light_sample_lease, older[i]) &&
                  store.HasLightSampleDemand(Coord(i), Epoch, Frame),
              "all prior active leases remain unchanged after failure");
      }
      // Reuse the same coordinate and same next lease ID after a refused
      // insertion. An orphaned index would intercept its ordinary insertion.
      store.RequestLightSample(target, Epoch, Frame, Retain);
    }
    else
    {
      Check(!measured.refusals && measured.attempts == prefix,
            "the first accepted prefix accounts the complete ordinary allocator path");
      result.successful_requests = measured.attempts;
    }
    const auto admitted = store.Find(target)->light_sample_lease;
    Check(admitted.id == older.back().id + 1 && admitted.through_frame == Frame + Retain &&
              admitted.fresh_queued == fresh && admitted.fresh_generation == (fresh ? 1u : 0u) &&
              store.GetLightSampleQueueSize() == WarmCount + 1,
          "one exact executable lease is admitted with no duplicate or skipped identity");

    const auto renew = [&]
    {
      store.RequestLightSample(target, Epoch, Frame + 2, Retain);
      store.RequestLightSample(target, Epoch, Frame, Retain);
    };
    if (refused)
    {
      // Retry allocations ran outside the failed epoch. The last successful
      // prefix still owns its measured nodes, so only refused cases can open
      // another observation epoch before this store is destroyed.
      {
        observation::Scope allocation(0);
        renew();
      }
      Check(!observation::Snapshot().attempts, "TTL renewal and duplicate requests are allocation-free");
    }
    else
      renew();
    auto renewed = admitted;
    renewed.through_frame += 2;
    Check(SameLease(store.Find(target)->light_sample_lease, renewed) &&
              store.GetLightSampleQueueSize() == WarmCount + 1,
          "TTL renewal and duplicate requests preserve the lease and queue topology");

    std::array<size_t, WarmCount + 1> calls{};
    const auto visit = [&](glm::ivec3 coord)
    {
      const auto index = coord.x - Coord(0).x;
      Check(index >= 0 && static_cast<size_t>(index) < calls.size() &&
                coord == Coord(static_cast<size_t>(index)), "visit an admitted source coordinate");
      ++calls[static_cast<size_t>(index)];
    };
    const size_t visit_budget = 2 * calls.size();
    const auto drained = fresh
        ? store.DrainLightSampleDemands(Epoch, Frame, visit_budget, visit, no_work)
        : store.DrainLightSampleDemands(Epoch, Frame, visit_budget, visit);
    for (const auto count : calls)
      Check(count == 1, "the retry and every older request are each visited once");
    Check(drained.active == calls.size() && drained.stale == 0 && drained.expired == 0 &&
              (!fresh || (drained.fresh_active == calls.size() && drained.fair_active == 0)),
          "the ordinary and fresh queues contain only matching admitted leases");
    const auto expired = fresh
        ? store.DrainLightSampleDemands(Epoch, Frame + Retain + 3, visit_budget, visit, no_work)
        : store.DrainLightSampleDemands(Epoch, Frame + Retain + 3, visit_budget, visit);
    const auto *retained = store.Find(target);
    Check(expired.expired == calls.size() && !expired.active && !expired.stale &&
              !store.GetLightSampleQueueSize() &&
              retained && retained->incarnation == TargetIncarnation &&
              SameLease(retained->light_sample_lease, {}),
          "ordinary and fresh ownership expires cleanly without losing the target geometry record");
    if (!refused)
    {
      result.fresh_visits = drained.fresh_active;
      result.fair_visits = fresh ? drained.fair_active : drained.active;
      result.expired = expired.expired;
      break;
    }
  }
  Check(result.successful_requests >= 2 && result.refusal_prefixes == result.successful_requests,
        "all ordinary allocation refusal prefixes were observed before acceptance");
  return result;
}

inline Json ToJson(const ProfileResult &value)
{
  return {{"refusal_prefixes", value.refusal_prefixes},
          {"successful_requests", value.successful_requests}, {"fresh_visits", value.fresh_visits},
          {"fair_visits", value.fair_visits}, {"expired", value.expired}};
}

inline void Run(const std::filesystem::path &reportPath)
{
  Check(!std::filesystem::exists(reportPath), "use a fresh light sample admission receipt");
  if (!reportPath.parent_path().empty())
    std::filesystem::create_directories(reportPath.parent_path());
  const auto ordinary = Exercise(false);
  const auto fresh = Exercise(true);
  Check(fresh.refusal_prefixes > ordinary.refusal_prefixes,
        "the warmed fresh lane must exercise a real deque allocation after the ordinary list/index");
  const auto payload = Json{{"schema", "light-sample-admission-refusal.v1"}, {"status", "PASS"},
                            {"warm_leases", WarmCount}, {"epoch", Epoch}, {"frame", Frame},
                            {"ordinary", ToJson(ordinary)}, {"fresh", ToJson(fresh)},
                            {"fresh_extra_refusal_prefixes", fresh.refusal_prefixes - ordinary.refusal_prefixes},
                            {"exact_retry", true}, {"old_leases_retained", true},
                            {"zero_allocation_renewal", true}, {"no_orphan_rows", true}}.dump(2) + '\n';
  std::FILE *out = nullptr;
#if defined(_WIN32)
  Check(_wfopen_s(&out, reportPath.c_str(), L"wbx") == 0 && out,
        "open a fresh light sample admission receipt");
#else
  out = std::fopen(reportPath.c_str(), "wbx");
  Check(out, "open a fresh light sample admission receipt");
#endif
  const auto written = std::fwrite(payload.data(), 1, payload.size(), out);
  const auto closed = std::fclose(out);
  Check(written == payload.size() && closed == 0, "write the complete admission receipt");
  std::cout << "light_sample_admission_refusal ordinary=" << ordinary.refusal_prefixes
            << " fresh=" << fresh.refusal_prefixes << " status=PASS\n";
}
} // namespace cutum::light_sample_admission_fixture
