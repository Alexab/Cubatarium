#pragma once
#include "World/Lighting/ChunkLighting.h"
#include "World/Streaming/ColumnRelitRecordDomain.h"

namespace cutum
{
// Local column work only. Every invocation uses a fresh typed reservation.
// A repeated XZ can reduce the live set, never increase the per-call price.
struct ColumnWorldPass
{
  struct Limits
  {
    uint64_t sections{}, submissions{}, retained{}, calls{}, keys{}, nodes{}, bytes{};
  };
  static std::optional<Limits> Sync(const UColumnRecordStore &store, int low,
                                     int high, bool full, bool entry_sky)
  {
    if (low > high) return std::nullopt;
    const auto slices = uint64_t(int64_t(FloorDiv(high, CHUNK_SIZE)) -
                                 FloorDiv(low, CHUNK_SIZE) + 1);
    // Full begins with a 3x3 stack. Each frontier adds at most one
    // horizontal and one vertical layer. Entry sky is a subset of that
    // initial stack, including when a Flat solve starts from one column.
    constexpr uint64_t layers = kRelightFrontierIterationsFull;
    const uint64_t width = full ? 3 + layers * 2 : (entry_sky ? 3 : 1);
    const auto sections = width * width * (slices + (full ? layers * 2 : 0));
    const auto planner = ColumnRelitRecordDomain::Project(store, sections, 1, true, false, false);
    if (!planner) return std::nullopt;
    // Before solving, one pending-light note can also enter Lighting.
    return Price(store, {sections, 0, 0, planner->calls + 3, planner->keys + 1});
  }

  enum class Source { Maintenance, Repair, Begin, Placement };
  static std::optional<Limits> Direct(const UColumnRecordStore &store, Source source,
      uint64_t work = 0, uint64_t debt = 0, int radius = 0)
  {
    constexpr uint64_t calls = ColumnFlowRecordDomain::ExternalCalls(true);
    Limits v;
    switch (source)
    {
      case Source::Maintenance:
        // Pending and sticky each visit at most work keys. Sticky may
        // write LitReady twice and may also request a relight.
        if (work > UINT64_MAX / (9 + calls)) return std::nullopt;
        v.submissions = work;
        v.keys = 2 * work;
        v.calls = (9 + calls) * work;
        break;
      case Source::Repair:
      {
        if (radius < 0) return std::nullopt;
        const uint64_t width = 2 * uint64_t(radius) + 1;
        const auto square = width * width;
        if (debt > UINT64_MAX - square || work > UINT64_MAX - square - debt)
          return std::nullopt;
        v.keys = work + debt + square;
        // First mesh and relight can both run, followed by a void note.
        if (v.keys > UINT64_MAX / (2 * calls + 3)) return std::nullopt;
        v.submissions = 2 * v.keys;
        v.calls = (2 * calls + 3) * v.keys;
        break;
      }
      case Source::Begin:
        if (debt > UINT64_MAX / (2 * calls)) return std::nullopt;
        v.keys = debt;
        v.submissions = 2 * debt;
        v.calls = calls * v.submissions;
        break;
      case Source::Placement:
        v.keys = v.submissions = 1;
        v.calls = calls;
        break;
      default: return std::nullopt;
    }
    return Price(store, v);
  }

  struct Witness
  {
    std::optional<Limits> sync, maintenance, begin, repair, placement;
    uint64_t solves{}, chunks{}, requests[4]{};
    bool valid{true};
  };
  inline static thread_local Witness *observer{};
  struct Scope
  {
    Witness *prior = observer;
    explicit Scope(Witness &w) { observer = &w; }
    ~Scope() { observer = prior; }
    Scope(const Scope &) = delete;
  };
  static void Note(Source source)
  {
    if (auto *w = observer)
    {
      const auto &limit = source == Source::Maintenance ? w->maintenance :
          source == Source::Begin ? w->begin :
          source == Source::Repair ? w->repair : w->placement;
      const auto count = ++w->requests[size_t(source)];
      w->valid &= limit && count <= limit->submissions;
    }
  }
private:
  static std::optional<Limits> Price(const UColumnRecordStore &store, Limits v)
  {
    const auto start = store.ReadBirthSource();
    const auto previous = start.TypedNodesUpper();
    if (!previous || v.keys > UINT64_MAX - *previous) return std::nullopt;
    v.retained = *previous;
    v.nodes = v.retained + v.keys;
    if (v.nodes >= SIZE_MAX / start.node_request_bytes) return std::nullopt;
    v.bytes = (v.nodes + 1) * start.node_request_bytes;
    return v;
  }
};
}
