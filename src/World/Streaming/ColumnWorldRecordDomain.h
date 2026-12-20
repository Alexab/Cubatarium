#pragma once
#include "World/Streaming/ColumnFlowRecordDomain.h"
#include "World/Streaming/VisualStagePolicy.h"

namespace cutum
{
// Inputs of one world admission, captured before any record writes. Calls
// count possible store entries, not successful job submissions or heap nodes.
struct ColumnWorldRecordDomain
{
  static constexpr size_t ForwardSlots = 2;
  static constexpr int Approach = kVisualStageFirstMeshRelightApproachHoriz;
  static constexpr uint64_t NearColumns = (2 * Approach + 1) * (2 * Approach + 1);
  ColumnRecordBirthSource predecessor;
  const void *cache{}, *pending_owner{};
  uint64_t unfinished{}, pending{};
  int min_y{}, max_y{}, requested{};
  bool moving{};

  struct Limits
  {
    uint64_t keys{}, visits{}, calls{}, nodes{}, bytes{};
  };

  bool Same(const ColumnWorldRecordDomain &other) const noexcept
  {
    return predecessor.Same(other.predecessor) && cache == other.cache &&
           pending_owner == other.pending_owner && unfinished == other.unfinished &&
           pending == other.pending && min_y == other.min_y && max_y == other.max_y &&
           requested == other.requested && moving == other.moving;
  }

  std::optional<Limits> FocusUpper() const noexcept
  {
    if (!cache || !pending_owner || min_y > max_y) return std::nullopt;
    // A clean census can still admit two approaching replacements in motion.
    if (requested <= 0 || (!unfinished && !pending && !moving)) return Price(0, 0, 0);
    // Initial key set plus unique near pending keys and two forward picks.
    // Moving an existing key into a reserved slot costs no additional key.
    const auto extra = std::min(pending, NearColumns) + ForwardSlots;
    if (unfinished > UINT64_MAX - extra) return std::nullopt;
    const auto keys = unfinished + extra;
    const auto slices = uint64_t(int64_t(FloorDiv(max_y, CHUNK_SIZE)) -
                                 FloorDiv(min_y, CHUNK_SIZE) + 1);
    // A slice can ask for coverage (prepare, mirror, pending) or directly
    // request a focus repair. Allow both even if dirty admission is refused.
    if (keys > UINT64_MAX / (4 * slices)) return std::nullopt;
    return Price(keys, keys * slices, 4 * keys * slices);
  }

  std::optional<Limits> SingleUpper(ColumnRecordProducerKind kind) const noexcept
  {
    using Kind = ColumnRecordProducerKind;
    switch (kind)
    {
      // RenderReady includes the final inflight reset. Settled mesh repair
      // can also set Meshing. All nested operations use the same XZ.
      case Kind::WorldEmerge:
      case Kind::WorldRenderReady:
      case Kind::WorldSettledRepair:
      case Kind::WorldPending: return Price(1, 1, 3);
      case Kind::WorldFocusRepair: return Price(1, 1, 1);
      default: return std::nullopt;
    }
  }

  std::optional<Limits> WithDerived(const ColumnFlowRecordDomain &flow) const noexcept
  {
    if (!predecessor.Same(flow.predecessor) || flow.min_y != min_y ||
        flow.max_y != max_y) return std::nullopt;
    const auto v = flow.DerivedUpper();
    if (!v) return std::nullopt;
    // NoteColumnRepairNeeded only marks sticky membership. A void note
    // may call TryNotePendingLightBeforeMesh once, even after a transfer
    // refusal. Charge a separate key conservatively for every such note.
    return Price(v->transfer + v->void_notes, v->void_notes,
                 v->calls + 3 * v->void_notes);
  }

private:
  std::optional<Limits> Price(uint64_t keys, uint64_t visits, uint64_t calls) const noexcept
  {
    const auto before = predecessor.TypedNodesUpper();
    if (!before || keys >= UINT64_MAX - *before) return std::nullopt;
    const auto nodes = *before + keys;
    if (nodes >= SIZE_MAX / predecessor.node_request_bytes) return std::nullopt;
    return Limits{keys, visits, calls, nodes, (nodes + 1) * predecessor.node_request_bytes};
  }
};
}
