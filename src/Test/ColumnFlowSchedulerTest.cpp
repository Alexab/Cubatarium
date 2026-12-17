#include "World/Streaming/ColumnFlowScheduler.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/ColumnRenderablePolicy.h"
#include "World/Streaming/ColumnRecord.h"
#include "Test/OrdinaryNewObservation.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <unordered_map>

namespace
{

int gFails = 0;

void Expect(bool cond, const char *msg)
{
  if (!cond)
  {
    std::cerr << "FAIL: " << msg << "\n";
    ++gFails;
  }
}

void TestTicketAdmission(bool original)
{
  using namespace cutum;
  const ColumnWorkItem first{{17, -4}, ColumnWorkKind::FirstMesh, 10, false, 2};
  const ColumnWorkItem replacement{{17, -4}, ColumnWorkKind::FirstMesh, 20, false, 3};
  for (const size_t prefix : {size_t{0}, size_t{1}})
  {
    if (original && prefix == 0)
      continue;
    UColumnFlowScheduler scheduler;
    const auto empty_bytes = scheduler.GetAllocationSnapshot().live_bytes;
    bool threw = false;
    observation::Counts counts;
    {
      observation::Scope allocate(prefix);
      try
      {
        scheduler.Enqueue(first);
      }
      catch (const std::bad_alloc &)
      {
        threw = true;
      }
      counts = observation::Snapshot();
    }
    Expect(threw && counts.refusals == 1, "controlled admission refuses one allocation");
    if (original && prefix == 1)
    {
      ColumnWorkItem drained;
      Expect(scheduler.LiveCount() == 1 && scheduler.HeapCount() == 0 &&
                 scheduler.Contains(first.column, first.kind) &&
                 scheduler.Enqueue(first) && !scheduler.DrainOne(drained),
             "original queue acknowledges an unexecutable ticket after allocation refusal");
      std::cout << "column_first_mesh_original live=1 ordered=0 retry_accepted=1 drained=0\n";
      return;
    }
    Expect(scheduler.LiveCount() == 0 && scheduler.HeapCount() == 0 &&
               scheduler.GetAllocationSnapshot().live_bytes == empty_bytes,
           "refusal rolls back fresh live and ordered entries");
    Expect(scheduler.Enqueue(first), "ordinary retry admits a complete ticket");
    ColumnWorkItem accepted;
    Expect(scheduler.GetLiveTicket(first.column, accepted) && accepted.generation == 1,
           "refusal leaves the first executable generation available");
    const auto live_bytes = scheduler.GetAllocationSnapshot().live_bytes;
    {
      observation::Scope allocate(0);
      Expect(scheduler.Enqueue(replacement) && observation::Snapshot().attempts == 0,
             "same-column replacement reuses its two admitted nodes");
    }
    ColumnWorkItem drained;
    Expect(scheduler.LiveCount() == 1 && scheduler.HeapCount() == 1 &&
               scheduler.GetAllocationSnapshot().live_bytes == live_bytes &&
               scheduler.DrainOne(drained) && drained.generation == 2 &&
               drained.cy == kColumnWorkWholeColumnCy && drained.priority == 20 &&
               !scheduler.DrainOne(drained),
           "one executable ticket delivers the widened scope after retry and replacement");
  }
  std::cout << "column_first_mesh prefixes=2 replacement_allocations=0\n";
}

} // namespace

int main(int argc, char **argv)
{
  using cutum::ColumnWorkItem;
  using cutum::ColumnWorkKind;
  using cutum::UColumnFlowScheduler;

  if (argc == 2 && std::string_view(argv[1]) == "--admission-baseline")
  {
    TestTicketAdmission(true);
    return gFails != 0;
  }
  TestTicketAdmission(false);
  UColumnFlowScheduler s;
  {
    UColumnFlowScheduler bounded;
    const auto empty=bounded.GetAllocationSnapshot();
    size_t full_bytes=0,peak_bytes=0;
    for(int round=0;round<2;++round) {
      for(size_t n=0;n<UColumnFlowScheduler::kMaxLiveTickets;++n)
        Expect(bounded.Enqueue({static_cast<int>(n),17},ColumnWorkKind::FirstMesh,1),
               "allocator cohort admitted through actual cap");
      const auto full=bounded.GetAllocationSnapshot();
      Expect(full.live_allocations==empty.live_allocations+2*UColumnFlowScheduler::kMaxLiveTickets,
             "scheduler accounts live-map and priority-index nodes");
      if(round==0) full_bytes=full.live_bytes;
      else Expect(full.live_bytes==full_bytes,"scheduler repeated cohort has same byte charge");
      Expect(!bounded.Enqueue({9000,17},ColumnWorkKind::FirstMesh,1),"full scheduler refuses new allocation");
      Expect(bounded.GetAllocationSnapshot().live_bytes==full_bytes,"refusal allocates no overflow storage");
      for(int n=0;n<10000;++n)
        bounded.Enqueue({n%static_cast<int>(UColumnFlowScheduler::kMaxLiveTickets),17},ColumnWorkKind::FirstMesh,2+n%3);
      const auto merged=bounded.GetAllocationSnapshot();
      Expect(merged.live_bytes==full_bytes,"reranking at saturation retains exact live byte charge");
      if(round==0) peak_bytes=merged.peak_bytes;
      else Expect(merged.peak_bytes==peak_bytes,"reranking peak does not accumulate across cohorts");
      bounded.Clear();
      Expect(bounded.GetAllocationSnapshot().live_bytes==empty.live_bytes,
             "clear releases all ticket nodes retaining only reserved empty containers");
    }
    std::cout << "scheduler_empty_allocator_bytes=" << empty.live_bytes
              << " scheduler_full_allocator_bytes=" << full_bytes
              << " scheduler_peak_allocator_bytes=" << peak_bytes
              << " scheduler_inline_bytes=" << sizeof(UColumnFlowScheduler) << '\n';
    {
      UColumnFlowScheduler source;
      source.Enqueue({-7,11},ColumnWorkKind::FirstMesh,9);
      UColumnFlowScheduler copy(source);
      source.Clear();
      Expect(copy.ContainsColumn({-7,11}) &&
          source.GetAllocationSnapshot().live_bytes==empty.live_bytes,
          "copied scheduler owns allocations independently of source clear");
      bounded=copy;
    }
    ColumnWorkItem copied;
    Expect(bounded.DrainOne(copied) && copied.column==glm::ivec2(-7,11) &&
        bounded.GetAllocationSnapshot().live_bytes==empty.live_bytes,
        "assigned scheduler survives source destruction and releases own nodes");
  }
  {
    cutum::UColumnRecordStore records;
    const auto empty=records.GetAllocationSnapshot();
    constexpr size_t count=2048;
    size_t full_bytes=0;
    for(int round=0;round<2;++round) {
      for(size_t n=0;n<count;++n) records.GetOrCreate({static_cast<int>(n),-17});
      const auto full=records.GetAllocationSnapshot();
      Expect(full.live_bytes>=empty.live_bytes+count*sizeof(cutum::ColumnRecord),
             "allocator charge includes all record payload and node storage");
      Expect(full.live_allocations==empty.live_allocations+count,
             "each world record has one accounted ordered node");
      if(round==0) full_bytes=full.live_bytes;
      else Expect(full.live_bytes==full_bytes && full.peak_bytes==full_bytes,
                  "repeated world cohorts do not retain prior allocation history");
      for(int n=0;n<10000;++n) records.GetOrCreate({n%static_cast<int>(count),-17});
      records.InvalidateFlowIntents();
      Expect(records.GetAllocationSnapshot().live_bytes==full.live_bytes,
             "coalescing and generation reset allocate no overflow storage");
      records.Erase({0,-17});
      Expect(records.GetAllocationSnapshot().live_bytes<full.live_bytes,
             "exact column retirement releases allocator charge");
      records.Clear();
      const auto cleared=records.GetAllocationSnapshot();
      Expect(cleared.live_bytes==empty.live_bytes && cleared.live_allocations==empty.live_allocations,
             "world clear releases all nodes back to empty-container baseline");
    }
    std::cout << "world_record_empty_allocator_bytes=" << empty.live_bytes
              << " world_record_node_bytes=" << (full_bytes-empty.live_bytes)/count
              << " world_record_store_inline_bytes=" << sizeof(cutum::UColumnRecordStore) << '\n';
  }
  {
    cutum::UColumnRecordStore records;
    for(int x=0;x<2000;++x) records.SetFlowJobStage({x,9},cutum::ColumnJobStage::Absent);
    Expect(records.Size()==0,"absent stage projection creates no world records");
    records.SetFlowJobStage({-2,7},cutum::ColumnJobStage::Meshing);
    records.SetFlowJobStage({8,-4},cutum::ColumnJobStage::PendingLight);
    Expect(records.Size()==2 && records.GetFlowJobStage({-2,7})==cutum::ColumnJobStage::Meshing,
           "stage projection shares existing world-column ownership");
    records.SetFlowJobStage({-2,7},cutum::ColumnJobStage::Absent);
    Expect(records.GetFlowJobStage({8,-4})==cutum::ColumnJobStage::PendingLight,
           "retiring stage preserves neighbour projection");
    records.InvalidateFlowIntents();
    Expect(records.GetFlowJobStage({8,-4})==cutum::ColumnJobStage::Absent,
           "flow domain clear retires projection without scanning records");
    records.SetFlowJobStage({8,-4},cutum::ColumnJobStage::RenderReady);
    records.Erase({8,-4}); records.GetOrCreate({8,-4});
    Expect(records.GetFlowJobStage({8,-4})==cutum::ColumnJobStage::Absent,
           "new column occupancy cannot inherit prior stage");
    std::cout << "column_record_payload_bytes=" << sizeof(cutum::ColumnRecord)
              << " intent_slot_bytes=" << sizeof(cutum::ColumnFlowIntent) << '\n';
  }
  {
    UColumnFlowScheduler full;
    bool accepted=true;
    for(size_t i=0;i<UColumnFlowScheduler::kMaxLiveTickets;++i)
      accepted=full.Enqueue({static_cast<int>(i),0},ColumnWorkKind::FirstMesh,10) && accepted;
    Expect(accepted && full.LiveCount()==UColumnFlowScheduler::kMaxLiveTickets,"scheduler accepts declared capacity");
    Expect(!full.Enqueue({-1,0},ColumnWorkKind::FirstMesh,10) && full.CapacityRefusedCount()==1,
           "new key is explicitly refused at capacity");
    ColumnWorkItem merged{}; merged.column={0,0}; merged.cy=-3; merged.priority=90;
    Expect(full.Enqueue(merged),"existing key coalesces at capacity");
    merged.cy=2;
    Expect(full.Enqueue(merged),"second signed scope coalesces at capacity");
    ColumnWorkItem out{};
    Expect(full.DrainOne(out) && out.column==glm::ivec2(0,0) &&
        out.cy==cutum::kColumnWorkWholeColumnCy,"saturated queue retains merged signed obligation");
    Expect(full.Enqueue({-1,0},ColumnWorkKind::FirstMesh,10),"released slot accepts formerly refused key");
    size_t drained=0; bool successor=false;
    while(full.DrainOne(out)) { ++drained; successor=successor || out.column==glm::ivec2(-1,0); }
    Expect(drained==UColumnFlowScheduler::kMaxLiveTickets && successor,
           "capacity refusal evicts no accepted work and successor drains");
  }
  {
    cutum::UColumnRecordStore records;
    ColumnWorkItem a{}; a.column={-2,7}; a.cy=-3;
    ColumnWorkItem b=a; b.column={8,-4}; b.cy=2;
    records.NoteFlowIntent(a,11); records.NoteFlowIntent(b,11);
    Expect(records.ForgetFlowIntents(a.column),"forget retires retained intent for exact column");
    Expect(!records.FindFlowIntents(a.column,11)->flow_intent[1].pending &&
        records.FindFlowIntents(b.column,11)->flow_intent[1].pending,"forget preserves neighbour intent");
    records.InvalidateFlowIntents();
    Expect(!records.FindFlowIntents(b.column,11),"clear generation prevents retained work resurrection");
    records.NoteFlowIntent(a,11);
    Expect(records.FindFlowIntents(a.column,11) && !records.FindFlowIntents(b.column,11),
        "fresh intent re-enters same world epoch without reviving other retired columns");
    records.NoteFlowIntent(a,12);
    Expect(!records.FindFlowIntents(a.column,11) && records.FindFlowIntents(a.column,12),
        "world epoch replacement rejects predecessor intent");
  }
  {
    cutum::UColumnRecordStore records;
    const glm::ivec2 column{-7,9};
    auto &record=records.GetOrCreate(column);
    ColumnWorkItem a{}; a.cy=-3; a.priority=90; a.scan_full_focus=true;
    auto b=a; b.cy=2; b.priority=20; b.scan_full_focus=false;
    auto &intent=record.flow_intent[static_cast<size_t>(ColumnWorkKind::FirstMesh)];
    intent.Merge(a); intent.Merge(b);
    Expect(intent.pending && intent.cy==cutum::kColumnWorkWholeColumnCy &&
        intent.priority==90 && intent.scan_full_focus,"world intent retains both signed scopes and urgency");
    auto &relight=record.flow_intent[static_cast<size_t>(ColumnWorkKind::RelightThenMesh)];
    relight.Merge(a);
    intent={};
    Expect(!intent.pending && relight.pending,"admitting one kind preserves another pending intent");
    for(int n=0;n<10000;++n) relight.Merge(b);
    Expect(records.Size()==1,"repeated admission intent does not allocate overflow entries");
    records.Erase(column);
    const auto &replacement=records.GetOrCreate(column);
    bool empty=true;
    for(const auto &item:replacement.flow_intent) empty=empty && !item.pending;
    Expect(empty,"column retirement does not transfer old intent to replacement");
    records.Clear();
    Expect(records.Size()==0,"world clear retires admission intent with record");
  }
  {
    cutum::UColumnRecordStore records;
    for(int x=-70;x<70;++x) records.GetOrCreate({x,-9});
    std::optional<uint64_t> cursor;
    std::vector<glm::ivec2> keys;
    records.CollectKeysAfter(cursor,10000,keys);
    Expect(keys.size()==64,"record replay batch is capped at64 keys");
    const auto retired=keys.back();
    records.Erase(retired); // Cursor's exact key need not remain resident.
    records.GetOrCreate({1000,-9});
    std::unordered_map<uint64_t,int> seen;
    for(int batch=0;batch<3;++batch) {
      records.CollectKeysAfter(cursor,64,keys);
      for(const auto key:keys) ++seen[cutum::PackColumnKey(key)];
    }
    Expect(seen.size()==records.Size() && seen.count(cutum::PackColumnKey(retired))==0,
           "bounded cursor covers surviving and inserted keys after retirement");
    records.CollectKeysAfter(cursor,0,keys);
    Expect(keys.empty(),"zero replay budget visits no records");
    records.Clear(); records.GetOrCreate({-1,-2});
    records.CollectKeysAfter(cursor,64,keys);
    Expect(keys.size()==1 && keys.front()==glm::ivec2(-1,-2),
           "key cursor safely resumes after world store replacement");
  }
  Expect(s.Enqueue({1, 2}, ColumnWorkKind::FirstMesh, 10),"new ticket accepts scope ownership");
  s.Enqueue({1, 2}, ColumnWorkKind::FirstMesh, 99); // refresh urgency
  Expect(s.Size() == 1, "same column+kind refreshes to one live ticket");
  Expect(!s.Enqueue({1, 2}, ColumnWorkKind::RelightThenMesh, 5),"competing kind explicitly leaves ownership with caller");
  Expect(s.Size() == 1, "lower-rank RelightThenMesh on FirstMesh denied");
  Expect(s.ContainsColumn({1, 2}), "column occupied");
  Expect(s.DeniedCount() >= 1, "denied competing lower producer");
  // ColPipe P1: higher ExclusiveRank upgrades occupied column.
  {
    UColumnFlowScheduler u;
    u.Enqueue({9, 9}, ColumnWorkKind::RemeshSeam, 30);
    u.Enqueue({9, 9}, ColumnWorkKind::FirstMesh, 80);
    Expect(u.UpgradeCount() >= 1, "RemeshSeam→FirstMesh upgrades");
    Expect(u.Contains({9, 9}, ColumnWorkKind::FirstMesh),
           "upgraded to FirstMesh");
    Expect(!u.Contains({9, 9}, ColumnWorkKind::RemeshSeam),
           "old RemeshSeam cancelled");
    ColumnWorkItem up{};
    Expect(u.DrainOne(up), "drain upgraded");
    Expect(up.kind == ColumnWorkKind::FirstMesh, "drained FirstMesh");
    Expect(!u.DrainOne(up), "no stale RemeshSeam after upgrade");
  }
  ColumnWorkItem a{};
  Expect(s.DrainOne(a), "drain first");
  Expect(a.priority == 99, "refreshed urgency kept");
  Expect(a.kind == ColumnWorkKind::FirstMesh, "kind FirstMesh");
  Expect(!s.ContainsColumn({1, 2}), "column free after drain");
  Expect(!s.DrainOne(a), "empty");

  // TD-ARCH-026: RemeshSeam is the hide=>repair ticket kind.
  s.Enqueue({3, 4}, ColumnWorkKind::RemeshSeam, 30);
  s.Enqueue({3, 4}, ColumnWorkKind::RemeshSeam, 99);
  Expect(s.Size() == 1, "RemeshSeam ticket refreshed to one live");
  Expect(s.Contains({3, 4}, ColumnWorkKind::RemeshSeam),
         "Contains RemeshSeam while queued");
  ColumnWorkItem c{};
  Expect(s.DrainOne(c), "drain RemeshSeam");
  Expect(c.kind == ColumnWorkKind::RemeshSeam, "repair ticket kind");
  Expect(c.priority == 99, "RemeshSeam urgency refreshed");
  Expect(c.column.x == 3 && c.column.y == 4, "repair ticket column");
  Expect(!s.Contains({3, 4}, ColumnWorkKind::RemeshSeam),
         "Contains false after drain");

  // Full-width coordinates must not collide (M02/A05).
  {
    UColumnFlowScheduler w;
    w.Enqueue({1, 0}, ColumnWorkKind::FirstMesh, 10);
    w.Enqueue({1, 65536}, ColumnWorkKind::FirstMesh, 20);
    Expect(w.LiveCount() == 2, "distinct full-width columns");
    Expect(w.ContainsColumn({1, 65536}), "far Z column retained");
  }

  // Sticky without mesh + far stale ⇒ FirstMesh / RelightThenMesh (ColPipe P1).
  {
    using cutum::EnqueueStickyStaleRepairTickets;
    UColumnFlowScheduler t;
    EnqueueStickyStaleRepairTickets(t, {0, 0}, {{1, 0}}, {{5, 0}});
    Expect(t.Contains({1, 0}, ColumnWorkKind::FirstMesh), "sticky FirstMesh");
    Expect(!t.Contains({1, 0}, ColumnWorkKind::RemeshSeam),
           "exclusive: sticky not RemeshSeam proxy");
    Expect(t.Contains({5, 0}, ColumnWorkKind::RelightThenMesh),
           "stale RelightThenMesh");
    Expect(!t.Contains({5, 0}, ColumnWorkKind::RemeshSeam),
           "stale RemeshSeam denied");
  }

  // Cruise SOTA: PromoteRelight coalesce = one ticket (scheduler exclusive +
  // executor RequestPromote max-prio flush). Scheduler side:
  {
    UColumnFlowScheduler flush_s;
    flush_s.Enqueue({2, 2}, ColumnWorkKind::PromoteRelight, 95);
    flush_s.Enqueue({2, 2}, ColumnWorkKind::PromoteRelight, 40);
    Expect(flush_s.Size() == 1, "PromoteRelight refresh one live ticket");
    ColumnWorkItem pr{};
    Expect(flush_s.DrainOne(pr), "drain PromoteRelight");
    Expect(pr.priority == 95, "Promote keeps max priority on refresh");
    flush_s.Enqueue({3, 3}, ColumnWorkKind::FirstMesh, 100);
    flush_s.Enqueue({3, 3}, ColumnWorkKind::PromoteRelight, 50);
    Expect(flush_s.Size() == 1, "Promote on FirstMesh denied (lower rank)");
    Expect(flush_s.DeniedCount() >= 1, "Promote on occupied column denied");
    Expect(flush_s.Contains({3, 3}, ColumnWorkKind::FirstMesh),
           "FirstMesh remains after denied Promote");
    Expect(!flush_s.Contains({3, 3}, ColumnWorkKind::PromoteRelight),
           "Promote did not replace FirstMesh");
    // FirstMesh upgrades Promote if Promote was first:
    UColumnFlowScheduler up_s;
    up_s.Enqueue({4, 4}, ColumnWorkKind::PromoteRelight, 50);
    up_s.Enqueue({4, 4}, ColumnWorkKind::FirstMesh, 100);
    Expect(up_s.UpgradeCount() >= 1, "Promote→FirstMesh upgrade");
    ColumnWorkItem p{};
    Expect(up_s.DrainOne(p), "drain upgraded FirstMesh");
    Expect(p.kind == ColumnWorkKind::FirstMesh, "FirstMesh after upgrade");
  }

  {
    UColumnFlowScheduler repeated;
    for (int n = 0; n < 10000; ++n)
      repeated.Enqueue({1, 2}, ColumnWorkKind::FirstMesh, 100);
    Expect(repeated.LiveCount() == 1 && repeated.HeapCount() == 1,
           "identical demand cannot grow tombstone heap");
  }

  {
    UColumnFlowScheduler refreshed;
    for(int n=0;n<2000;++n)
      refreshed.Enqueue({1,2},ColumnWorkKind::FirstMesh,n);
    Expect(refreshed.LiveCount()==1 && refreshed.HeapCount()==1,
           "changing urgency retains one ordered entry per live column");
    for(int n=0;n<2000;++n) {
      refreshed.RemoveColumn({1,2});
      refreshed.Enqueue({1,2},ColumnWorkKind::FirstMesh,n);
    }
    Expect(refreshed.LiveCount()==1 && refreshed.HeapCount()==1,
           "remove and reissue cannot accumulate retired entries");
    refreshed.RemoveColumn({1,2});
    Expect(refreshed.HeapCount()==0,"removal releases ordered storage immediately");
    refreshed.Enqueue({2,2},ColumnWorkKind::FirstMesh,7);
    refreshed.Enqueue({3,2},ColumnWorkKind::FirstMesh,9);
    refreshed.Enqueue({4,2},ColumnWorkKind::FirstMesh,9);
    ColumnWorkItem out{};
    Expect(refreshed.DrainOne(out) && out.column==glm::ivec2(3,2),"highest priority oldest tie drains first");
    Expect(refreshed.DrainOne(out) && out.column==glm::ivec2(4,2),"equal priority retains FIFO");
    Expect(refreshed.DrainOne(out) && out.column==glm::ivec2(2,2),"lower priority retained");
  }

  // Negative chunk coordinates are concrete targets, not range sentinels.
  {
    UColumnFlowScheduler signed_y;
    ColumnWorkItem exact{};
    exact.column = {5, 6};
    exact.kind = ColumnWorkKind::FirstMesh;
    exact.priority = 80;
    exact.cy = -1;
    signed_y.Enqueue(exact);
    ColumnWorkItem broad = exact;
    broad.cy = cutum::kColumnWorkWholeRemeshBandCy;
    broad.priority = 90;
    signed_y.Enqueue(broad);
    ColumnWorkItem drained{};
    Expect(signed_y.DrainOne(drained), "signed-Y work is drainable");
    Expect(drained.cy == cutum::kColumnWorkWholeColumnCy,
           "broad refresh retains negative slice and broad obligation");
  }

  // A single live ticket must retain both requested signed slices.
  for (int mode=0; mode<3; ++mode)
  {
    UColumnFlowScheduler merged;
    ColumnWorkItem old{}; old.column={-7,9}; old.cy=-3;
    old.kind=mode==1 ? ColumnWorkKind::RemeshSeam : ColumnWorkKind::FirstMesh;
    old.priority=90; old.scan_full_focus=true;
    merged.Enqueue(old);
    ColumnWorkItem next=old; next.cy=2; next.priority=20; next.scan_full_focus=false;
    next.kind=mode==2 ? ColumnWorkKind::RelightThenMesh : ColumnWorkKind::FirstMesh;
    if(mode==2) Expect(merged.ReplaceColumnTicket(next,old.kind),"explicit dependent replacement accepted");
    else merged.Enqueue(next);
    ColumnWorkItem out{};
    Expect(merged.DrainOne(out),"merged signed-slice request drains");
    Expect(out.cy==cutum::kColumnWorkWholeColumnCy,"coalescing preserves both signed slices");
    Expect(out.scan_full_focus && out.priority==90,"coalescing preserves scan extent and urgency");
    Expect(!merged.DrainOne(out),"superseded ticket cannot run again");
    merged.Enqueue(next);
    Expect(merged.RemoveColumn(next.column),"remove retires live ticket");
    merged.Enqueue(old);
    Expect(merged.DrainOne(out) && out.cy==-3,"same-coordinate successor survives old tombstones");
    merged.Enqueue(next); merged.Clear();
    merged.Enqueue(old);
    Expect(merged.DrainOne(out) && out.cy==-3 && !merged.DrainOne(out),"clear retires old ticket without poisoning successor");
  }

  // N06: structural cooldown keys must not collide on negative Z / adjacent X.
  {
    using cutum::UColumnFlowExecutor;
    using K = UColumnFlowExecutor::CooldownKey;
    const auto k = ColumnWorkKind::FirstMesh;
    Expect(!(UColumnFlowExecutor::MakeCooldownKey({-1, -1}, k) ==
             UColumnFlowExecutor::MakeCooldownKey({-2, -1}, k)),
           "N06: (-1,-1) != (-2,-1)");
    Expect(!(UColumnFlowExecutor::MakeCooldownKey({0, -1}, k) ==
             UColumnFlowExecutor::MakeCooldownKey({255, -1}, k)),
           "N06: (0,-1) != (255,-1)");
    Expect(!(UColumnFlowExecutor::MakeCooldownKey({1, 2}, ColumnWorkKind::FirstMesh) ==
             UColumnFlowExecutor::MakeCooldownKey({1, 2}, ColumnWorkKind::RemeshSeam)),
           "N06: kind distinguishes same column");
    Expect(UColumnFlowExecutor::MakeCooldownKey({INT32_MIN, INT32_MAX}, k) ==
               UColumnFlowExecutor::MakeCooldownKey({INT32_MIN, INT32_MAX}, k),
           "N06: int32 edges self-equal");
    std::unordered_map<K, int, UColumnFlowExecutor::CooldownKeyHash> map;
    map[UColumnFlowExecutor::MakeCooldownKey({-1, -1}, k)] = 1;
    map[UColumnFlowExecutor::MakeCooldownKey({-2, -1}, k)] = 2;
    Expect(map.size() == 2, "N06: map stores both negative-Z neighbors");
  }

  if (gFails != 0)
  {
    std::cerr << gFails << " failures\n";
    return EXIT_FAILURE;
  }
  std::cout << "column_flow_scheduler_test: OK\n";
  return EXIT_SUCCESS;
}
