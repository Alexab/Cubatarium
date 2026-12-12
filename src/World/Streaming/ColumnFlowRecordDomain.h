#pragma once

#include "World/Streaming/ColumnInterestDomain.h"
#include "World/Streaming/ColumnRecord.h"
#include "World/Chunks/ChunkDimensions.h"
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
};
}
