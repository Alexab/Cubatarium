#pragma once
#include "World/Streaming/RelightInstallPlanner.h"
#include "World/Streaming/ColumnFlowScheduler.h"
#include <cstdint>
#include <limits>

namespace cutum
{
// Stack-only observation of the actual typed producer input. The digest uses
// defined unsigned wrap;it is not a storage bound,admission count or a lease.
struct ColumnRecordProducerProtocol
{
  uint64_t value{14695981039346656037ull},items{};bool known{true};
  void Add(uint64_t n) noexcept {for(unsigned i=0;i<8;++i){value^=(n>>(i*8))&255u;value*=1099511628211ull;}}
  void AddFocusDistance(int64_t distance) noexcept
  {
    Add(static_cast<uint32_t>(distance));
    if(distance<std::numeric_limits<int>::min()||distance>std::numeric_limits<int>::max())
    {
      Add(0x4453543634ull); // Extended distance word; original int inputs keep their digest.
      Add(static_cast<uint64_t>(distance));
    }
  }
  void Position(glm::ivec3 p) noexcept {Add(static_cast<uint32_t>(p.x));Add(static_cast<uint32_t>(p.y));Add(static_cast<uint32_t>(p.z));}
  void Count(size_t n) noexcept {Add(n);if(n>UINT64_MAX-items)known=false;else items+=n;}
  static ColumnRecordProducerProtocol FlowItem(const ColumnWorkItem &item,
                                               uint64_t epoch,uint64_t generation) noexcept
  {
    ColumnRecordProducerProtocol out;
    out.Position({item.column.x,item.cy,item.column.y});
    out.Add(static_cast<unsigned>(item.kind));out.Add(static_cast<uint32_t>(item.priority));
    out.Add(item.scan_full_focus);out.Add(item.generation);out.Add(epoch);out.Add(generation);out.Count(1);
    return out;
  }
  void Snapshot(const ColumnChunkSnapshot &s) noexcept
  {
    Position(s.coord);Add(s.has_greedy);Add(s.has_drawable);Add(s.is_dirty);Add(s.raa_pending);Add(s.gpu_pending);
    Add(s.inflight);Add(s.fully_dark);Add(s.soft_defer);Add(s.still_stale);Add(s.has_publish_progress);
    Add(static_cast<uint32_t>(s.prefer_kick_stall_frames));Add(static_cast<unsigned>(s.visual));Add(s.meshed_light_rev);Add(s.light_field_rev);
  }
  static ColumnRecordProducerProtocol Plan(const LitApplyPlan &p) noexcept
  {
    ColumnRecordProducerProtocol out;out.Add(static_cast<unsigned>(p.path));
    for(const auto *v:{&p.mark_dirty,&p.mark_dirty_priority,&p.prefer_kick_gpu,&p.request_raa})
    {out.Count(v->size());for(auto coord:*v)out.Position(coord);}
    out.Add(p.note_prefer_kick_stall);out.Add(p.enqueue_first_mesh);out.Position({p.first_mesh_column.x,0,p.first_mesh_column.y});
    out.Add(static_cast<unsigned>(p.fsm_after));out.Add(p.persistence_light_complete);out.Add(p.erase_pending_light);out.Add(p.erase_inflight);out.Add(p.skip_neighbor);
    out.Add(static_cast<uint32_t>(p.schedule_n));out.Add(static_cast<uint32_t>(p.skip_already_dirty_n));out.Add(static_cast<uint32_t>(p.skip_inflight_n));out.Add(static_cast<uint32_t>(p.suppress_enter_settled_n));return out;
  }
  static ColumnRecordProducerProtocol Input(const LitApplyColumnInput &p) noexcept
  {
    ColumnRecordProducerProtocol out;out.Position({p.column.x,0,p.column.y});out.Add(p.is_primary);out.Add(p.finalize_gate);
    out.Add(p.visible_slice_repair);out.Add(p.primary_only);out.Add(p.consume_mode);out.Add(p.defer_side);out.Add(p.enter_gate);out.Add(p.enter_quiesce);
    out.Add(p.suppress_relight_seam);out.Add(p.priority_mesh);out.Add(p.moving);out.AddFocusDistance(p.focus_horiz);out.Add(p.has_fm_ticket);
    out.Add(p.column_has_drawable);out.Add(p.soft_defer_empty_owned);out.Add(p.damp_soft_empty_remesh);out.Add(p.had_mesh);out.Add(p.any_drawable);
    out.Add(p.has_repair_ticket);out.Add(p.column_settled);out.Add(p.sticky_owned);out.Add(p.force_stale_ticket);out.Add(p.light_repair_once);
    out.Add(static_cast<uint32_t>(p.lit_band.min_y));out.Add(static_cast<uint32_t>(p.lit_band.max_y));out.Add(static_cast<uint32_t>(p.dirty_band.min_y));out.Add(static_cast<uint32_t>(p.dirty_band.max_y));
    out.Count(p.relit_chunks.size());for(const auto &s:p.relit_chunks)out.Snapshot(s);return out;
  }
};
}
