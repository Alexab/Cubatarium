#pragma once

#include "World/Streaming/ColumnInterestDomain.h"
#include "World/Streaming/ColumnRecord.h"
#include "World/Chunks/ChunkDimensions.h"
#include "World/Math/GridMath.h"
#include <climits>
#include <tuple>

namespace cutum
{
// Direct record operations of one DrainBudget and one optional focus sync.
// Nested world/mesh producers have their own inputs. No ticket census is
// needed: a dispatch can admit new work before the next probe.
struct ColumnFlowRecordDomain
{
  static constexpr size_t ReplayKeys=64;
  static constexpr size_t IntentKinds=std::tuple_size_v<decltype(ColumnRecord::flow_intent)>;
  static constexpr int ProbeBudget(int requested) noexcept
  {
    // Keep the four-entry scratch reservation even for a replay-only drain.
    return std::clamp(requested,1,4)*4;
  }
  // One TickDerived. The request here is recover_n, independent of the
  // drain budget. Assume all conditional paths can run, including both
  // no-ticket and fallback repairs on the same vectors.
  static constexpr int PendingLimit(int n) noexcept
  { return int(std::clamp<int64_t>(int64_t(n)*4,64,INT_MAX)); }
  static constexpr int StickyLimit(int n) noexcept
  { return std::max(2,n/2); }
  static constexpr int Priority(int64_t value) noexcept
  { return int(std::clamp<int64_t>(value,INT_MIN,INT_MAX)); }

  struct DerivedLimits
  {
    uint64_t pending{},sticky{},recovery{},enqueue{},transfer{},calls{},nodes{},bytes{};
    uint64_t void_notes{},repair_notes{};
  };
  // External EnqueueForWorld sets one intent, then the bound consumer may
  // enqueue and transfer that same key. Staging worlds stop at the intent.
  static constexpr uint64_t ExternalCalls(bool bound_world) noexcept
  { return bound_world ? 3 : 1; }

  struct Limits
  {
    uint64_t replay{},probes{},dispatches{},enqueue{},transfer{},stage{},work{},truth{};
    uint64_t slice_visits{},calls{},nodes{},bytes{};
  };
  ColumnRecordBirthSource predecessor;
  const void *executor{},*scheduler{};
  uint64_t generation{},mesh_epoch{};
  glm::ivec3 focus{0};
  int radius{},requested{},min_y{},max_y{};
  bool bound{};

  std::optional<Limits> Upper() const noexcept
  {
    const auto previous=predecessor.TypedNodesUpper();
    if(!bound||!previous||!executor||!scheduler||!generation||generation==UINT64_MAX||
       mesh_epoch==UINT64_MAX||min_y>max_y)return std::nullopt;
    const auto ring=ColumnInterestDomain::Read(focus,radius).ColumnsUpper();
    if(!ring)return std::nullopt;
    const auto slices=uint64_t(int64_t(FloorDiv(max_y,CHUNK_SIZE))-FloorDiv(min_y,CHUNK_SIZE)+1);
    Limits v;
    v.replay=ReplayKeys*IntentKinds;
    v.probes=requested>0?ProbeBudget(requested):0;
    v.dispatches=std::min(v.probes,uint64_t(std::max(0,requested)));
    v.enqueue=v.replay+1; // one pending promotion before replay
    // Prepare before dequeue, then either defer or retry the dispatched job.
    v.transfer=v.enqueue+2*v.probes;
    v.work=v.dispatches;
    v.truth=radius<0?0:*ring;
    if(v.truth>(UINT64_MAX-1)/(1+2*slices))return std::nullopt;
    v.slice_visits=v.truth*(1+2*slices);
    v.stage=v.truth+v.dispatches;
    v.calls=v.enqueue+v.transfer+v.work+v.stage+v.truth;
    // Replay revisits existing records. A promotion or a probed ticket
    // may need a new key. Stage and work reuse it. Sync touches each XZ once.
    const auto extra=1+v.probes+v.truth;
    if(extra>=UINT64_MAX-*previous)return std::nullopt;
    v.nodes=*previous+extra;
    if(v.nodes>=SIZE_MAX/predecessor.node_request_bytes)return std::nullopt;
    v.bytes=(v.nodes+1)*predecessor.node_request_bytes;
    return v;
  }

  std::optional<DerivedLimits> DerivedUpper() const noexcept
  {
    if(!Upper())return std::nullopt;
    const auto previous=*predecessor.TypedNodesUpper();
    const auto columns=radius<0 ? 0 : *ColumnInterestDomain::Read(focus,radius).ColumnsUpper();
    DerivedLimits v;
    v.pending=std::min<uint64_t>(columns,PendingLimit(requested));
    v.sticky=std::min<uint64_t>(columns,StickyLimit(requested));
    // Empty pending list can still enqueue one focus fallback.
    v.recovery=requested>0 ? std::max<uint64_t>(1,std::min<uint64_t>(requested,v.pending)) : 0;
    // First mesh, orphan, recovery, two focus paths, six ring slots, sticky.
    v.enqueue=1+(v.pending!=0)+v.recovery+2+6+v.sticky;
    // Repair cap <=12 plus four stale slots. Extra passes consume only
    // unused stale slots. Both waves can submit through AdmissionSink.
    constexpr uint64_t stale=16,dark=12;
    v.transfer=v.enqueue+2*(stale+dark);
    v.calls=v.enqueue+v.transfer+1; // SetDesired reuses the first mesh key
    v.void_notes=2*dark;
    v.repair_notes=v.sticky+stale;
    // World notes are separate producer inputs. Promotion waits for drain.
    if(v.transfer>=UINT64_MAX-previous)return std::nullopt;
    v.nodes=previous+v.transfer;
    if(v.nodes>=SIZE_MAX/predecessor.node_request_bytes)return std::nullopt;
    v.bytes=(v.nodes+1)*predecessor.node_request_bytes;
    return v;
  }
};
}
