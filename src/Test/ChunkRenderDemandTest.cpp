#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Lighting/LightSampleApproach.h"
#include "World/Mesh/Contracts/SeamCoverageManifest.h"
#include "World/Streaming/RelightInstallPlanner.h"

#include <algorithm>
#include <cstdio>
#include <cstddef>
#include <utility>
#include <cstdlib>
#include <limits>
#include <stdexcept>

namespace cutum
{
// No production data or runtime policy. This common-field probe also compiles
// against the original .cpp, whose cursor names the last-visited anchor.
struct ChunkRenderDemandMaintenanceTestAccess
{
  static glm::ivec3 Cursor(const UChunkRenderDemandStore &store)
  {
    return store.ReconcileCursorCoord_;
  }
  static size_t Buckets(const UChunkRenderDemandStore &store)
  {
    return store.Records_.bucket_count();
  }
};
}

namespace
{

int gFails = 0;

void Expect(bool cond, const char *msg)
{
  if (!cond)
  {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++gFails;
  }
}

void TestMaintenanceContinuation()
{
  using cutum::UChunkRenderDemandStore;
  using Access = cutum::ChunkRenderDemandMaintenanceTestAccess;
  static constexpr int target_count = 257, budget = 128, churn_passes = 256;
  const auto seed = [](UChunkRenderDemandStore &store, glm::ivec3 coord,
                       uint64_t revision = 1)
  {
    store.NoteDemand(coord, revision, revision);
    store.Find(coord)->attempt_created_ms = 1.0;
  };
  const auto bounded = [](const UChunkRenderDemandStore::ReconcileStats &stats)
  {
    Expect(stats.checked >= 0 && stats.checked <= budget,
           "maintenance visits stay within the original 128 budget");
    Expect(stats.reclaim_coords.size() <= 16,
           "maintenance keeps the original 16 reclaim bound");
  };
  {
    UChunkRenderDemandStore fixed;
    for (int i = 0; i < target_count; ++i)
      seed(fixed, {i, 0, 0});
    const auto initial_cursor = Access::Cursor(fixed);
    Expect(fixed.ReconcileMaintenance(0, 1000.0).checked == 0 &&
               Access::Cursor(fixed) == initial_cursor,
           "zero maintenance budget preserves continuation");
    int cancelled = 0, calls = 0, max_checked = 0;
    size_t max_reclaim = 0;
    for (int pass = 0; pass < 3; ++pass)
    {
      const auto stats = fixed.ReconcileMaintenance(budget, 1000.0);
      ++calls;
      bounded(stats);
      cancelled += stats.orphan_active;
      max_checked = std::max(max_checked, stats.checked);
      max_reclaim = std::max(max_reclaim, stats.reclaim_coords.size());
    }
    Expect(cancelled == target_count,
           "257 static records drain within ceil(257/128)=3 calls");
    for (int i = 0; i < target_count; ++i)
      Expect(!fixed.Find({i, 0, 0})->has_active_attempt,
             "static drain visits every original record");
    std::printf("maintenance_static calls=%d total_cancelled=%d "
                "max_checked=%d max_reclaim=%zu\n",
                calls, cancelled, max_checked, max_reclaim);
  }
  {
    UChunkRenderDemandStore churn;
    bool persistent[target_count];
    std::fill(std::begin(persistent), std::end(persistent), true);
    for (int i = 0; i < target_count; ++i)
      seed(churn, {i, 0, 0});
    size_t previous_buckets = Access::Buckets(churn);
    int natural_rehashes = 0, deadline = 3, elapsed = 0;
    int passes = 0, anchor_erases = 0, max_checked = 0;
    int deadline_windows = 0, deadline_checks = 0, deadline_failures = 0;
    size_t max_reclaim = 0;
    uint64_t revision = 1;
    int arrival = 0;
    for (int pass = 0; pass < churn_passes; ++pass)
    {
      const auto stats = churn.ReconcileMaintenance(budget, 1000.0);
      ++passes;
      bounded(stats);
      max_checked = std::max(max_checked, stats.checked);
      max_reclaim = std::max(max_reclaim, stats.reclaim_coords.size());
      if (++elapsed >= deadline)
      {
        ++deadline_windows;
        for (int i = 0; i < target_count; ++i)
          if (persistent[i])
          {
            const bool target_visited = !churn.Find({i, 0, 0})->has_active_attempt;
            ++deadline_checks;
            if (!target_visited) ++deadline_failures;
            Expect(target_visited,
                   "persistent targets meet their predeclared fairness deadline");
          }
      }
      // Positive: remove its next anchor. Genuine original .cpp control:
      // remove its actual last-visited anchor, exercising the old reset.
      const auto anchor = Access::Cursor(churn);
      if (anchor.y == 0 && anchor.z == 0 && anchor.x >= 0 &&
          anchor.x < target_count)
        persistent[anchor.x] = false;
      if (churn.Find(anchor)) ++anchor_erases;
      churn.Remove(anchor);
      seed(churn, anchor, revision);
      // Exactly two genuinely new arrivals per pass; no reserve/rehash API.
      for (int added = 0; added < 2; ++added)
        seed(churn, {100000 + arrival++, 0, 1}, revision);
      const auto buckets = Access::Buckets(churn);
      if (buckets != previous_buckets)
      {
        ++natural_rehashes;
        previous_buckets = buckets;
        // Re-arm surviving targets at the actual rehash boundary. All
        // current N waiters precede future arrivals, so ceil(N/128) calls
        // suffice under the same continued two-arrival/anchor-erase churn.
        ++revision;
        for (int i = 0; i < target_count; ++i)
          if (persistent[i])
            seed(churn, {i, 0, 0}, revision);
        deadline = static_cast<int>((churn.Size() + budget - 1) / budget);
        elapsed = 0;
      }
    }
    Expect(natural_rehashes > 0,
           "bounded growth exercises natural unordered_map rehash");
    int survivors = 0;
    for (int i = 0; i < target_count; ++i)
      if (persistent[i]) ++survivors;
    Expect(survivors > 0, "fairness retains original persistent target witnesses");
    Expect(elapsed >= deadline, "final rehash fairness deadline was exercised");
    std::printf("maintenance_churn passes=%d arrivals=%d anchor_erases=%d "
                "natural_rehashes=%d surviving_original_targets=%d "
                "deadline_windows=%d deadline_checks=%d deadline_failures=%d "
                "last_deadline_calls=%d last_elapsed_calls=%d "
                "max_checked=%d max_reclaim=%zu\n",
                passes, arrival, anchor_erases, natural_rehashes, survivors,
                deadline_windows, deadline_checks, deadline_failures,
                deadline, elapsed, max_checked, max_reclaim);
    const auto original_cursor = Access::Cursor(churn);
    auto copy = churn;
    UChunkRenderDemandStore assigned;
    seed(assigned, {-1, -1, -1});
    assigned = churn;
    for (int i = 0; i < target_count; ++i)
    {
      seed(copy, {i, 0, 0}, 99);
      seed(assigned, {i, 0, 0}, 99);
    }
    for (int i = 0; i < arrival; ++i)
    {
      seed(copy, {100000 + i, 0, 1}, 99);
      seed(assigned, {100000 + i, 0, 1}, 99);
    }
    size_t copy_cancelled = 0, assigned_cancelled = 0;
    for (size_t pass = 0; pass < (churn.Size() + budget - 1) / budget; ++pass)
    {
      const auto copied = copy.ReconcileMaintenance(budget, 1000.0);
      const auto copied_assignment = assigned.ReconcileMaintenance(budget, 1000.0);
      bounded(copied);
      bounded(copied_assignment);
      copy_cancelled += copied.orphan_active;
      assigned_cancelled += copied_assignment.orphan_active;
    }
    Expect(copy_cancelled == copy.Size() &&
               assigned_cancelled == assigned.Size(),
           "copy and assignment retain every independently owned ring node");
    Expect(Access::Cursor(churn) == original_cursor &&
               churn.Find({0, 0, 0})->desired_geom_rev != 99,
           "copy/assignment do not share records or maintenance cursors");
    copy.Clear();
    Expect(copy.ReconcileMaintenance(budget, 1000.0).checked == 0,
           "clear retires the maintenance ring");
    seed(copy, {7, 7, 7});
    Expect(copy.ReconcileMaintenance(budget, 1000.0).orphan_active == 1,
           "first insert after clear starts an independent ring");
    auto moved = std::move(copy);
    Expect(moved.Find({7, 7, 7}) != nullptr,
           "move transfers the actual mapped ring");
    if (copy.Size() == 0)
    {
      seed(copy, {8, 8, 8});
      Expect(copy.ReconcileMaintenance(budget, 1000.0).orphan_active == 1,
             "moved-from empty store starts a fresh ring without clear");
    }
    UChunkRenderDemandStore moved_assignment;
    seed(moved_assignment, {-7, -7, -7});
    moved_assignment = std::move(moved);
    Expect(moved_assignment.Find({7, 7, 7}) != nullptr,
           "move assignment replaces the previous ring owner");
    if (moved.Size() == 0)
    {
      seed(moved, {9, 9, 9});
      Expect(moved.ReconcileMaintenance(budget, 1000.0).orphan_active == 1,
             "move-assigned empty source also starts its own ring");
    }
    moved_assignment.Remove({7, 7, 7});
    Expect(moved_assignment.Size() == 0 &&
               moved_assignment.ReconcileMaintenance(budget, 1000.0).checked == 0,
           "last-node erase retires the ring");
    seed(moved_assignment, {10, 10, 10});
    Expect(moved_assignment.ReconcileMaintenance(budget, 1000.0).orphan_active == 1,
           "insert after last-node erase starts an independent ring");
  }
  {
    UChunkRenderDemandStore identities;
    for (int i = 0; i < target_count; ++i)
    {
      const glm::ivec3 coord{i, 2, 0};
      seed(identities, coord);
      identities.BindIdentity(coord, 7, 42);
      identities.RequestLightSample(coord, 8, 0, 2);
      identities.RemoveGeometry(coord);
      seed(identities, coord);
    }
    int cancelled = 0;
    for (int pass = 0; pass < 3; ++pass)
    {
      const auto stats = identities.ReconcileMaintenance(budget, 1000.0);
      bounded(stats);
      cancelled += stats.orphan_active;
    }
    Expect(cancelled == target_count,
           "identity/world-epoch/geometry resets preserve ring membership");
  }
  using Record = cutum::ChunkRenderDemandRecord;
  // Appended after the previous uint64 tail: this offset is the old complete
  // record size for the pinned ABI. Measured peaks never become source caps.
  static_assert(offsetof(Record, maintenance_links) % alignof(Record) == 0,
                "old record has no new tail-padding ambiguity");
  std::printf("maintenance layout old_record=%zu new_record=%zu delta=%zu "
              "links=%zu store=%zu extra_heap_owners=0\n",
              offsetof(Record, maintenance_links), sizeof(Record),
              sizeof(Record) - offsetof(Record, maintenance_links),
              sizeof(Record::MaintenanceLinks), sizeof(UChunkRenderDemandStore));
}

} // namespace

int main()
{
#ifdef _WIN32
  _putenv("CUBATARIUM_VISIBILITY_AUDIT=1");
#else
  setenv("CUBATARIUM_VISIBILITY_AUDIT", "1", 1);
#endif
  using cutum::ChunkDemandAllowsColumnFaceDebtClear;
  using cutum::ChunkDemandCutoverEnabled;
  using cutum::ChunkRenderDemandRecord;
  using cutum::ColumnChunkSnapshot;
  using cutum::DemandResult;
  using cutum::InstallResult;
  using cutum::LitApplyPlan;
  using cutum::TryPreferKickOrForceDirty;
  using cutum::UChunkRenderDemandStore;

  TestMaintenanceContinuation();

  UChunkRenderDemandStore store;
  store.Clear();

  {
    cutum::UChunk chunk({1, -3, 4});
    UChunkRenderDemandStore calculations;
    const auto settle = [&]()
    {
      calculations.NoteLightCalculationSettled(
          chunk.GetCoord(), 7, chunk.GetIncarnation(),
          chunk.GetLightFieldRevision(), chunk.GetBlockIdRevision());
    };
    const auto current = [&]()
    {
      return cutum::LightSettlementMatchesCurrentChunk(
          calculations.Find(chunk.GetCoord()), &chunk, 7);
    };
    settle();
    Expect(current(), "calculation matches its original section input");
    const auto light_before_edit = chunk.GetLightFieldRevision();
    chunk.SetBlockLocal({2, 3, 4}, 8);
    Expect(chunk.GetLightFieldRevision() == light_before_edit,
           "geometry edit precedes any light recomputation");
    Expect(!current(), "geometry edit invalidates unchanged light field proof");
    settle();
    chunk.SetFluidLocal({2, 3, 4}, cutum::FluidCellState::Flowing(3));
    Expect(chunk.GetLightFieldRevision() == light_before_edit,
           "fluid edit also leaves light field untouched");
    Expect(current(), "fluid-only input edit keeps block-based light settlement current");
    settle();
    chunk.SetWeatherState(0.4f, 30.0);
    Expect(current(), "unrelated weather metadata preserves light calculation");
    chunk.SetLightLocal({2, 3, 4}, 9, 0);
    Expect(!current(), "light field replacement invalidates old calculation");
    settle();
    Expect(!cutum::LightSettlementMatchesCurrentChunk(
               calculations.Find(chunk.GetCoord()), &chunk, 8),
           "world generation is part of calculation identity");
    chunk.ResetForReuse(chunk.GetCoord());
    Expect(!current(), "recycled section cannot inherit calculation proof");
  }

  const glm::ivec3 c{1, 2, 3};
  Expect(store.NoteDemand(c, 5, 7) == DemandResult::NewDemand,
         "first NewDemand");
  Expect(store.NoteDemand(c, 5, 7) == DemandResult::Coalesced,
         "same Coalesced");

  ChunkRenderDemandRecord *rec = store.Find(c);
  Expect(rec != nullptr, "record exists");
  if (rec)
  {
    rec->published_geom_rev = 5;
    rec->published_light_rev = 7;
    rec->retained_awaiting_successor = false;
  }
  Expect(store.NoteDemand(c, 5, 7) == DemandResult::AlreadySatisfied,
         "published meets desired");

  // OpenSky dark repair is owned per slice and closes only on a newer,
  // identity-matched publication for the required light revision.
  {
    store.Clear();
    const glm::ivec3 slice{4, 2, 9};
    store.BindIdentity(slice, /*world_epoch=*/3, /*incarnation=*/71);
    Expect(store.NoteDemand(slice, 10, 20, 0, 0.0, 3, 71) ==
               DemandResult::NewDemand,
           "OpenSky baseline demand");
    const uint64_t first_attempt = DemandActiveAttemptId(store, slice);
    Expect(store.NoteInstallResult(slice, InstallResult::Published, 10, 20,
                                   first_attempt),
           "OpenSky baseline publication");
    store.NoteOpenSkyRepairRequired(slice, /*event_id=*/5,
                                    /*target_light_rev=*/20);
    Expect(store.IsOpenSkyRepairPending(slice, 5, 20),
           "OpenSky repair starts pending");
    Expect(!store.IsOpenSkyRepairPublished(slice, 5, 20),
           "baseline publication cannot satisfy new repair");

    Expect(store.NoteDemand(slice, 11, 20, 0, 0.0, 3, 71) ==
               DemandResult::NewDemand,
           "OpenSky repair creates successor demand");
    const uint64_t repair_attempt = DemandActiveAttemptId(store, slice);
    Expect(!store.NoteInstallResult(slice, InstallResult::Published, 11, 20,
                                    first_attempt),
           "pre-OpenSky attempt cannot close repair");
    Expect(store.IsOpenSkyRepairPending(slice, 5, 20),
           "stale publication leaves repair pending");
    Expect(store.NoteInstallResult(slice, InstallResult::Published, 11, 20,
                                   repair_attempt),
           "matching successor publication accepted");
    Expect(store.IsOpenSkyRepairPublished(slice, 5, 20),
           "newer publication closes exact event");
    const ChunkRenderDemandRecord *published_repair = store.Find(slice);
    Expect(published_repair &&
               published_repair->open_sky_repair_published_attempt_id ==
                   repair_attempt &&
               published_repair->open_sky_repair_published_geom_rev == 11 &&
               published_repair->open_sky_repair_published_light_rev == 20,
           "published repair keeps explicit attempt and revision witness");
    store.NoteOpenSkyRepairRequired(slice, 5, 20);
    Expect(store.IsOpenSkyRepairPublished(slice, 5, 20),
           "duplicate event observation does not reopen repair");

    store.NoteOpenSkyRepairRequired(slice, /*event_id=*/6,
                                    /*target_light_rev=*/20);
    Expect(store.IsOpenSkyRepairPending(slice, 6, 20),
           "new gate event opens a new repair lifecycle");
    store.NoteInstallResult(slice, InstallResult::Published, 11, 20,
                            repair_attempt);
    Expect(store.IsOpenSkyRepairPending(slice, 6, 20),
           "previous event publication cannot close new event");
    Expect(store.NoteDemand(slice, 12, 20, 0, 0.0, 3, 71) ==
               DemandResult::NewDemand,
           "second OpenSky event creates successor demand");
    const uint64_t second_repair_attempt = DemandActiveAttemptId(store, slice);
    store.NoteInstallResult(slice, InstallResult::Published, 12, 20,
                            second_repair_attempt);
    Expect(store.IsOpenSkyRepairPublished(slice, 6, 20),
           "second event closes on its own publication");

    store.BindIdentity(slice, /*world_epoch=*/3, /*incarnation=*/72);
    Expect(!store.HasOpenSkyRepairPending(slice, 20) &&
               !store.HasOpenSkyRepairPublished(slice, 20),
           "chunk reincarnation retires OpenSky repair state");

    const glm::ivec3 zero_light_slice{5, 2, 9};
    store.NoteDemand(zero_light_slice, 1, 0);
    const uint64_t zero_light_baseline =
        DemandActiveAttemptId(store, zero_light_slice);
    store.NoteInstallResult(zero_light_slice, InstallResult::Published, 1, 0,
                            zero_light_baseline);
    store.NoteOpenSkyRepairRequired(zero_light_slice, 9, 0);
    Expect(store.HasOpenSkyRepairPending(zero_light_slice, 0),
           "zero light revision can still own OpenSky repair");
    store.NoteDemand(zero_light_slice, 2, 0);
    const uint64_t zero_light_attempt =
        DemandActiveAttemptId(store, zero_light_slice);
    store.NoteInstallResult(zero_light_slice, InstallResult::Published, 2, 0,
                            zero_light_attempt);
    Expect(store.IsOpenSkyRepairPublished(zero_light_slice, 9, 0),
           "zero-revision publication closes OpenSky repair");
  }

  store.NoteInstallResult(c, InstallResult::RetainedAwaitingSuccessor);
  Expect(store.NoteDemand(c, 8, 9) == DemandResult::NewDemand,
         "retain keeps successor NewDemand");
  rec = store.Find(c);
  Expect(rec && rec->retained_awaiting_successor, "retain flag set");
  Expect(rec && rec->desired_light_rev == 9, "successor light desire");

  store.NoteFaceDebt(c, 0x03u, /*peer_gen=*/42);
  store.NoteFaceDebtSatisfied(c, 0x01u, /*peer_gen=*/41);
  Expect(rec && (rec->face_debt_mask & 0x01u) != 0,
         "stale peer_gen keeps face0 debt");
  store.NoteFaceDebtSatisfied(c, 0x01u, /*peer_gen=*/42);
  Expect(rec && (rec->face_debt_mask & 0x01u) == 0,
         "matching peer clears face0");
  Expect(rec && (rec->face_debt_mask & 0x02u) != 0, "face1 kept");
  // A36 S2: re-demand raises waiting_peer_gen (monotonic).
  store.NoteFaceDebt(c, 0x02u, /*peer_gen=*/50);
  Expect(rec && rec->waiting_peer_gen[1] == 50, "face1 waiting raised to 50");
  store.NoteFaceDebt(c, 0x02u, /*peer_gen=*/60);
  Expect(rec && rec->waiting_peer_gen[1] == 60, "face1 waiting raised to 60");
  store.NoteFaceDebtSatisfied(c, 0x02u, /*peer_gen=*/0);
  Expect(rec && (rec->face_debt_mask & 0x02u) != 0,
         "peer_gen=0 must not clear waiting face");
  store.NoteFaceDebtSatisfied(c, 0x02u, /*peer_gen=*/60);
  Expect(rec && (rec->face_debt_mask & 0x02u) == 0, "matching 60 clears face1");

  // A39 P3: UnknownPeer (mask + waiting==0) — peer_gen=0 must not clear;
  // first real peer publication may clear.
  {
    store.Clear();
    const glm::ivec3 u{9, 0, 9};
    store.NoteFaceDebt(u, 0x01u, /*peer_gen=*/0);
    const ChunkRenderDemandRecord *ur = store.Find(u);
    Expect(ur && (ur->face_debt_mask & 0x01u) != 0, "UnknownPeer mask set");
    Expect(ur && ur->waiting_peer_gen[0] == 0, "UnknownPeer waiting stays 0");
    store.NoteFaceDebtSatisfied(u, 0x01u, /*peer_gen=*/0);
    Expect(store.Find(u) && (store.Find(u)->face_debt_mask & 0x01u) != 0,
           "UnknownPeer peer_gen=0 does not clear");
    store.NoteFaceDebtSatisfied(u, 0x01u, /*peer_gen=*/7);
    Expect(store.Find(u) && (store.Find(u)->face_debt_mask & 0x01u) == 0,
           "UnknownPeer first real pub clears");
  }

  // Cutover: column FaceDebt clear forbidden while flag ON (default ON).
  ChunkDemandCutoverEnabled() = true;
  Expect(!ChunkDemandAllowsColumnFaceDebtClear(),
         "cutover blocks column clear");
  ChunkDemandCutoverEnabled() = false;
  Expect(ChunkDemandAllowsColumnFaceDebtClear(),
         "rollback restores column clear");
  ChunkDemandCutoverEnabled() = true; // restore default for process

  // A37 H2: cutover ⇒ authority (cannot leave cutover ON with authority OFF).
  {
    using cutum::ChunkDemandAuthorityEnabled;
    store.Clear();
    const glm::ivec3 gate{2, 0, 2};
    Expect(store.NoteDemand(gate, 1, 1) == DemandResult::NewDemand,
           "gate NewDemand");
    ChunkDemandAuthorityEnabled() = false;
    ChunkDemandCutoverEnabled() = true;
    Expect(ChunkDemandAuthorityEnabled(), "cutover forces authority ON");
    const uint64_t aid =
        store.Find(gate) ? store.Find(gate)->active_attempt_id : 0;
    Expect(store.NoteStageProgress(gate, cutum::JobStage::Admitted, aid),
           "stage ok under cutover⇒authority");
    ChunkDemandAuthorityEnabled() = false;
    Expect(!store.NoteStageProgress(gate, cutum::JobStage::Uploaded, aid),
           "stage gated when authority OFF");
    (void)ChunkDemandCutoverEnabled();
    Expect(ChunkDemandAuthorityEnabled(),
           "re-read cutover re-enables authority");
    ChunkDemandAuthorityEnabled() = true;
  }

  // A37 H3: Published without explicit coverage must not auto-advance.
  {
    store.Clear();
    const glm::ivec3 cov{4, 0, 4};
    Expect(store.NoteDemand(cov, 3, 3, /*desired_coverage_gen=*/9) ==
               DemandResult::NewDemand,
           "coverage desire NewDemand");
    const uint64_t aid =
        store.Find(cov) ? store.Find(cov)->active_attempt_id : 0;
    Expect(aid != 0, "coverage desire mints attempt");
    Expect(!store.NoteInstallResult(cov, InstallResult::Published, 3, 3,
                                    /*attempt=*/0,
                                    /*published_coverage_gen=*/0),
           "A38: attempt 0 rejected while active");
    Expect(store.NoteInstallResult(cov, InstallResult::Published, 3, 3, aid,
                                   /*published_coverage_gen=*/0),
           "Published with matching attempt");
    const ChunkRenderDemandRecord *cr = store.Find(cov);
    Expect(cr && cr->published_coverage_gen == 0,
           "no auto-advance published coverage");
    Expect(cr && cr->desired_coverage_gen == 9, "desired coverage retained");
    // A38 R1: explicit coverage publish unlocks CoverageSatisfied.
    const DemandResult re =
        store.NoteDemand(cov, 3, 3, /*desired_coverage_gen=*/9);
    Expect(re == DemandResult::NewDemand || re == DemandResult::Coalesced,
           "re-desire after publish");
    const uint64_t aid2 =
        store.Find(cov) ? store.Find(cov)->active_attempt_id : 0;
    Expect(store.NoteInstallResult(cov, InstallResult::Published, 3, 3, aid2,
                                   /*published_coverage_gen=*/9),
           "explicit coverage publish");
    cr = store.Find(cov);
    Expect(cr && cr->published_coverage_gen == 9, "coverage published");
    Expect(store.StopConverged(), "stop after coverage publish");
  }

  // A38 R1: face debt clear advances published_coverage_gen.
  {
    store.Clear();
    const glm::ivec3 face{5, 0, 5};
    Expect(store.NoteDemand(face, 2, 2, /*desired_coverage_gen=*/1) ==
               DemandResult::NewDemand,
           "face coverage desire");
    store.NoteFaceDebt(face, 0x1u, /*peer_gen=*/3);
    Expect(store.Find(face) && store.Find(face)->face_debt_mask != 0,
           "face debt set");
    Expect(!store.StopConverged(), "stop blocked by face+coverage");
    store.NoteFaceDebtSatisfied(face, 0x1u, /*peer_gen=*/3);
    const ChunkRenderDemandRecord *fr = store.Find(face);
    Expect(fr && fr->face_debt_mask == 0, "face cleared");
    Expect(fr && fr->published_coverage_gen == 1,
           "coverage published on face clear");
    const uint64_t faid = fr->has_active_attempt ? fr->active_attempt_id : 0;
    if (faid != 0)
    {
      Expect(store.NoteInstallResult(face, InstallResult::Published, 2, 2, faid,
                                     DemandCoverageGenToPublish(store, face)),
             "geom/light publish");
    }
    else
    {
      store.NotePublishedRevs(face, 2, 2);
    }
    Expect(store.StopConverged(), "stop after face clear + publish");
  }

  // PERF-0.30: a face debt parked against an unloaded peer with every
  // revision published must not hold the stop unconverged forever.
  {
    store.Clear();
    const glm::ivec3 parked{7, 0, 7};
    Expect(store.NoteDemand(parked, 2, 2, /*desired_coverage_gen=*/0) ==
               DemandResult::NewDemand,
           "parked debt baseline demand");
    const uint64_t parked_attempt =
        store.Find(parked) ? store.Find(parked)->active_attempt_id : 0;
    Expect(store.NoteInstallResult(parked, InstallResult::Published, 2, 2,
                                   parked_attempt,
                                   /*published_coverage_gen=*/0),
           "parked debt full publication");
    store.NoteFaceDebt(parked, 0x1u, /*peer_gen=*/5);
    Expect(store.Find(parked) && store.Find(parked)->face_debt_mask != 0,
           "parked debt set");
    Expect(store.StopConverged(),
           "parked face debt with published demand converges");
    // The same debt with an unpublished coverage demand still blocks.
    Expect(store.NoteDemand(parked, 2, 2, /*desired_coverage_gen=*/3) ==
               DemandResult::NewDemand,
           "unpublished coverage desire re-raised");
    Expect(!store.StopConverged(),
           "face debt with unpublished coverage blocks stop");
  }

  const auto recon = store.ReconcileMaintenance(8);
  Expect(recon.checked >= 1, "reconcile scanned");

  // A40: maintenance cancels an ownerless Created attempt; the next real
  // producer re-admits the unchanged desired revisions with a fresh attempt.
  {
    store.Clear();
    const glm::ivec3 orphan{9, 0, 9};
    Expect(store.NoteDemand(orphan, 1, 2) == DemandResult::NewDemand,
           "orphan NewDemand");
    ChunkRenderDemandRecord *orec = store.Find(orphan);
    Expect(orec && orec->has_active_attempt, "orphan has active");
    Expect(orec && orec->last_progress_ms <= 0.0, "orphan no progress");
    Expect(orec && orec->attempt_created_ms > 0.0,
           "clockless producer receives a real creation timestamp");
    orec->attempt_created_ms = 1000.0;
    const auto r2 = store.ReconcileMaintenance(
        16, 1000.0 + UChunkRenderDemandStore::kOrphanGraceMs);
    Expect(r2.orphan_active >= 1, "orphan counted");
    orec = store.Find(orphan);
    const uint64_t cancelled_attempt_id = orec ? orec->active_attempt_id : 0;
    Expect(orec && !orec->has_active_attempt,
           "reconcile cancels orphan without an admission owner");
    Expect(store.CancelOrphanActiveAttempts(16) == 0,
           "reconcile leaves no orphan for secondary cleanup");
    Expect(store.NoteDemand(orphan, 1, 2) == DemandResult::NewDemand,
           "real producer re-admits unchanged desire");
    orec = store.Find(orphan);
    Expect(orec && orec->has_active_attempt &&
               orec->active_attempt_id != cancelled_attempt_id,
           "re-admitted desire owns a fresh attempt");
  }

  // A25 R1: unload/reload — CancelledSuperseded then new desire.
  {
    store.Clear();
    const glm::ivec3 u{4, 1, 4};
    store.NoteDemand(u, 10, 11);
    store.NoteInstallResult(u, InstallResult::CancelledSuperseded);
    Expect(store.NoteDemand(u, 12, 13) == DemandResult::NewDemand,
           "reload NewDemand after cancel");
  }

  // A24 FREEZE helpers (never RemoveChunk pending FD; cooldown not flood).
  {
    using cutum::ShouldCooldownForceEqualRevPendingFullyDark;
    using cutum::ShouldDropPendingFullyDarkMesh;
    using cutum::ShouldHealFullyDarkWithRelightOnly;
    using cutum::ShouldHealFullyDarkWithRemesh;
    Expect(!ShouldDropPendingFullyDarkMesh(true, true, true),
           "A24 R1: never drop pending FD mesh");
    Expect(!ShouldCooldownForceEqualRevPendingFullyDark(
               true, true, false, 1, /*frames=*/10, /*cooldown=*/45),
           "A24 R3: cooldown not yet");
    Expect(ShouldCooldownForceEqualRevPendingFullyDark(
               true, true, false, 1, /*frames=*/45, /*cooldown=*/45),
           "A24 R3: cooldown fires at 45f");
    Expect(!ShouldCooldownForceEqualRevPendingFullyDark(
               true, true, /*any_light_rev_ahead=*/true, 1, 100, 45),
           "A24 R3: no force when light rev ahead");
    Expect(ShouldHealFullyDarkWithRemesh(true, false), "sky → remesh heal");
    Expect(ShouldHealFullyDarkWithRelightOnly(true, false, false),
           "void → relight-only");
  }

  // A21-04: dirty+pending+no-progress+stall≥limit → PreferKick, not stall-only.
  ColumnChunkSnapshot chunk;
  chunk.coord = c;
  chunk.fully_dark = true;
  chunk.has_drawable = true;
  chunk.is_dirty = true;
  chunk.gpu_pending = true;
  chunk.has_publish_progress = false;
  chunk.prefer_kick_stall_frames = 100;
  LitApplyPlan plan;
  Expect(TryPreferKickOrForceDirty(plan, chunk, true, true), "planner acted");
  Expect(!plan.prefer_kick_gpu.empty(), "PreferKick pending job");
  Expect(plan.mark_dirty.empty() && plan.mark_dirty_priority.empty(),
         "no ForceDirty on pending path");
  const bool stall_only =
      plan.prefer_kick_gpu.empty() && plan.note_prefer_kick_stall;
  Expect(!stall_only, "not stall-only at age100");

  // Residual R2: equal-rev FullyDark with repair ticket must PreferKick/Dirty,
  // not silent continue (PlanPrimaryConsume early-out regression).
  {
    using cutum::LitApplyColumnInput;
    using cutum::PlanPrimaryConsume;
    LitApplyColumnInput in{};
    in.column = {1, 3};
    in.is_primary = true;
    in.consume_mode = true;
    in.has_repair_ticket = true;
    in.column_settled = false;
    in.focus_horiz = 2;
    ColumnChunkSnapshot fd{};
    fd.coord = c;
    fd.fully_dark = true;
    fd.has_drawable = true;
    fd.is_dirty = true;
    fd.gpu_pending = false;
    fd.meshed_light_rev = 7;
    fd.light_field_rev = 7; // equal-rev → NeedsRemesh false
    fd.prefer_kick_stall_frames = 100;
    in.relit_chunks.push_back(fd);
    LitApplyPlan p2 = PlanPrimaryConsume(in);
    Expect(p2.note_prefer_kick_stall || !p2.prefer_kick_gpu.empty() ||
               !p2.mark_dirty.empty() || !p2.mark_dirty_priority.empty(),
           "equal-rev FD with repair stays live");
  }

  // Under stall_limit: stall note only.
  LitApplyPlan plan_early;
  chunk.prefer_kick_stall_frames = 3;
  Expect(TryPreferKickOrForceDirty(plan_early, chunk, true, true),
         "early stall acted");
  Expect(plan_early.prefer_kick_gpu.empty(), "no PreferKick under limit");
  Expect(plan_early.note_prefer_kick_stall, "note stall under limit");

  // A26 N1: randomized event suite — reorder/cancel/unload/reload, 2 Y, 6
  // peers, peer-ready-before-subscribe, stop→Published, zero orphan / infinite
  // Retain.
  {
    using cutum::PeerReadyBeforeSubscribe;
    store.Clear();
    ChunkDemandCutoverEnabled() = true;
    const glm::ivec3 centers[2] = {{10, 0, 10}, {10, 1, 10}};
    const int dx[6] = {1, -1, 0, 0, 0, 0};
    const int dy[6] = {0, 0, 1, -1, 0, 0};
    const int dz[6] = {0, 0, 0, 0, 1, -1};
    unsigned seed = 0xA261u;
    auto rnd = [&seed]() -> unsigned
    {
      seed = seed * 1664525u + 1013904223u;
      return seed;
    };
    for (int iter = 0; iter < 48; ++iter)
    {
      const unsigned op = rnd() % 6u;
      const glm::ivec3 c0 = centers[rnd() % 2u];
      if (op == 0)
      {
        (void)store.NoteDemand(c0, 100 + (rnd() % 5u), 200 + (rnd() % 5u));
      }
      else if (op == 1)
      {
        store.NoteInstallResult(c0, InstallResult::CancelledSuperseded);
      }
      else if (op == 2)
      {
        store.NoteInstallResult(c0, InstallResult::RetainedAwaitingSuccessor);
        (void)store.NoteDemand(c0, 300 + (rnd() % 3u), 400 + (rnd() % 3u));
      }
      else if (op == 3)
      {
        const uint64_t g = 100 + (rnd() % 5u);
        const uint64_t l = 200 + (rnd() % 5u);
        store.NotePublishedRevs(c0, g, l);
        const uint64_t aid = DemandActiveAttemptId(store, c0);
        if (aid != 0)
        {
          store.NoteInstallResult(c0, InstallResult::Published, g, l, aid,
                                  DemandCoverageGenToPublish(store, c0));
        }
        else
        {
          store.NoteInstallResult(c0, InstallResult::Published, g, l);
        }
      }
      else if (op == 4)
      {
        const int f = static_cast<int>(rnd() % 6u);
        const glm::ivec3 peer{c0.x + dx[f], c0.y + dy[f], c0.z + dz[f]};
        const uint64_t need = 10 + (rnd() % 4u);
        store.NoteFaceDebt(c0, static_cast<uint8_t>(1u << f), need);
        const uint64_t pub = (rnd() & 1u) ? need : 0;
        Expect(PeerReadyBeforeSubscribe(pub, need) == (pub != 0),
               "peer-ready-before-subscribe");
        if (pub != 0)
        {
          store.NoteFaceDebtSatisfied(c0, static_cast<uint8_t>(1u << f), need);
        }
      }
      else
      {
        (void)store.ReconcileMaintenance(32);
      }
    }
    // Drain: publish every remaining desire, cancel orphans.
    for (const glm::ivec3 &c0 : centers)
    {
      for (int f = 0; f < 6; ++f)
      {
        const glm::ivec3 peer{c0.x + dx[f], c0.y + dy[f], c0.z + dz[f]};
        (void)peer;
      }
      if (ChunkRenderDemandRecord *r = store.Find(c0))
      {
        if (r->desired_geom_rev != 0 || r->desired_light_rev != 0)
        {
          const uint64_t aid = DemandActiveAttemptId(store, c0);
          store.NoteInstallResult(c0, InstallResult::Published,
                                  r->desired_geom_rev, r->desired_light_rev,
                                  aid, DemandCoverageGenToPublish(store, c0));
        }
      }
    }
    (void)store.ReconcileMaintenance(64);
    // A31: clear residual face debt + hard-cancel reminted Created orphans.
    for (const glm::ivec3 &c0 : centers)
    {
      store.NoteFaceDebtSatisfied(c0, /*face_mask=*/0x3Fu, /*peer_gen=*/100);
    }
    (void)store.CancelOrphanActiveAttempts(64);
    Expect(store.StopConverged(), "N1 stop converged after drain");
    Expect(store.CountUnsatisfiedDemands() == 0, "N1 zero unsatisfied");
  }

  // A26 N1: infinite Retain without successor desire fails StopConverged.
  {
    store.Clear();
    const glm::ivec3 bad{7, 0, 7};
    store.NoteDemand(bad, 1, 1);
    const uint64_t baid = DemandActiveAttemptId(store, bad);
    store.NoteInstallResult(bad, InstallResult::Published, 1, 1, baid);
    store.NoteInstallResult(bad, InstallResult::RetainedAwaitingSuccessor);
    Expect(!store.StopConverged(), "infinite Retain fails stop");
    store.NoteDemand(bad, 2, 2);
    if (ChunkRenderDemandRecord *r = store.Find(bad))
    {
      // Progress past Created so StopConverged accepts live successor.
      store.NoteStageProgress(bad, cutum::JobStage::Admitted,
                              r->active_attempt_id);
    }
    Expect(store.StopConverged(), "Retain+successor desire ok");
  }

  // A40 P3: stall > kStallFailMs → remint Created (keep desire, no Kick).
  {
    store.Clear();
    const glm::ivec3 stalled{11, 0, 11};
    Expect(store.NoteDemand(stalled, 5, 6) == DemandResult::NewDemand,
           "stall NewDemand");
    ChunkRenderDemandRecord *srec = store.Find(stalled);
    Expect(srec != nullptr, "stall record");
    const uint64_t aid = srec->active_attempt_id;
    Expect(store.NoteStageProgress(stalled, cutum::JobStage::Admitted, aid,
                                   /*now_ms=*/1000.0),
           "stall Admitted");
    srec = store.Find(stalled);
    Expect(srec && srec->last_progress_ms == 1000.0, "progress stamped");
    const auto rs = store.ReconcileMaintenance(16, /*now_ms=*/1000.0 + 30001.0);
    Expect(rs.stalled_reschedule >= 1, "A40 stall reschedule");
    srec = store.Find(stalled);
    Expect(srec && srec->has_active_attempt, "reminted active");
    Expect(srec && srec->active_stage == cutum::JobStage::Created,
           "reminted Created");
    Expect(srec && srec->desired_geom_rev == 5 && srec->desired_light_rev == 6,
           "desire kept");
  }

  // Visibility audit joins requests to real publication, independently of the
  // watched visual-black rings. Explicit timestamps keep this deterministic.
  {
    using cutum::DemandTransitionKind;
    using cutum::DemandTransitionSpan;
    using cutum::JobStage;
    using cutum::JobStageSpan;
    using cutum::UJobStageTrace;
    UJobStageTrace::ResetVisibilityLatencySummary();
    UJobStageTrace::NoteBlockEdit(20, 1, 30, /*event_ms=*/900.0);

    DemandTransitionSpan demand{};
    demand.cx = 20;
    demand.cy = 1;
    demand.cz = 30;
    demand.attempt_id = 9001;
    demand.kind = DemandTransitionKind::AttemptCreated;
    demand.event_ms = 1000.0;
    UJobStageTrace::NoteDemandTransition(demand);
    demand.kind = DemandTransitionKind::LightCalculationSettled;
    demand.event_ms = 1040.0;
    UJobStageTrace::NoteDemandTransition(demand);
    demand.kind = DemandTransitionKind::InstallPublished;
    demand.event_ms = 1100.0;
    UJobStageTrace::NoteDemandTransition(demand);

    JobStageSpan job{};
    job.job_id = 77;
    job.created_ms = 500.0;
    job.stage = JobStage::Admitted;
    job.elapsed_ms = 12.0;
    UJobStageTrace::Note(job);
    job.stage = JobStage::Started;
    job.elapsed_ms = 20.0;
    UJobStageTrace::Note(job);
    job.stage = JobStage::Built;
    job.elapsed_ms = 50.0;
    job.stage_ms = 30.0;
    UJobStageTrace::Note(job);
    job.stage = JobStage::Published;
    job.elapsed_ms = 110.0;
    UJobStageTrace::Note(job);

    const auto latency = UJobStageTrace::GetVisibilityLatencySummary();
    Expect(latency.demandToPublish.count == 1 &&
               latency.demandToPublish.maxMs == 100.0,
           "demand latency ends at actual publication");
    Expect(latency.demandToLightSettled.count == 1 &&
               latency.demandToLightSettled.maxMs == 40.0 &&
               latency.lightSettledToPublish.count == 1 &&
               latency.lightSettledToPublish.maxMs == 60.0,
           "light settlement and publication intervals recorded");
    Expect(latency.editToPublish.count == 1 && latency.pendingEdits == 0,
           "edit latency ends at actual publication");
    Expect(latency.meshCreatedToAdmitted.maxMs == 12.0 &&
               latency.meshCreatedToStarted.maxMs == 20.0 &&
               latency.meshBuild.maxMs == 30.0 &&
               latency.meshBuiltToPublish.maxMs == 60.0 &&
               latency.meshCreatedToPublish.maxMs == 110.0,
           "mesh queue, build and publication latencies recorded");
    Expect(latency.pendingAttempts == 0 && latency.attemptsCreated == 1,
           "published attempt leaves pending set");

    const DemandTransitionKind terminal_kinds[] = {
        DemandTransitionKind::InstallRetained,
        DemandTransitionKind::InstallRejected,
        DemandTransitionKind::InstallCancelled};
    for (int i = 0; i < 3; ++i)
    {
      demand.attempt_id = 9100 + i;
      demand.kind = DemandTransitionKind::AttemptCreated;
      demand.event_ms = 1200.0 + i * 20;
      UJobStageTrace::NoteDemandTransition(demand);
      demand.kind = terminal_kinds[i];
      demand.event_ms += 10.0;
      UJobStageTrace::NoteDemandTransition(demand);
    }
    demand.attempt_id = 9200;
    demand.kind = DemandTransitionKind::AttemptCreated;
    demand.event_ms = 1300.0;
    UJobStageTrace::NoteDemandTransition(demand);
    demand.previous_attempt_id = 9200;
    demand.attempt_id = 9201;
    demand.kind = DemandTransitionKind::AttemptReminted;
    demand.event_ms = 1400.0;
    UJobStageTrace::NoteDemandTransition(demand);
    demand.kind = DemandTransitionKind::AttemptCreated;
    UJobStageTrace::NoteDemandTransition(demand);
    demand.kind = DemandTransitionKind::InstallPublished;
    demand.event_ms = 1500.0;
    UJobStageTrace::NoteDemandTransition(demand);

    using cutum::RelightDeferralReason;
    UJobStageTrace::NoteRelightDeferred(30, 40,
                                        RelightDeferralReason::SoftCapOverflow);
    UJobStageTrace::NoteRelightDeferred(
        30, 40, RelightDeferralReason::VisibleExactReplacement);
    UJobStageTrace::NoteRelightDeferred(31, 40,
                                        RelightDeferralReason::FarthestTrim);
    UJobStageTrace::NoteRelightDeferred(32, 40, RelightDeferralReason::Other);
    const auto attributed = UJobStageTrace::GetVisibilityLatencySummary();
    Expect(attributed.attemptsTerminalWithoutPublish == 4 &&
               attributed.attemptsRetained == 1 &&
               attributed.attemptsRejected == 1 &&
               attributed.attemptsCancelled == 1 &&
               attributed.attemptsReminted == 1,
           "terminal attempt outcomes and remints attributed separately");
    Expect(attributed.relightSoftCapDeferred == 1 &&
               attributed.relightVisibleReplacementDeferred == 1 &&
               attributed.relightFarthestTrimDeferred == 1 &&
               attributed.relightOtherDeferred == 1 &&
               attributed.relightUniqueDeferredColumns == 3,
           "deferred relight reasons counted with unique ground columns");
    UJobStageTrace::ResetVisibilityLatencySummary();
    const auto reset = UJobStageTrace::GetVisibilityLatencySummary();
    Expect(reset.attemptsCreated == 0 && reset.attemptsRetained == 0 &&
               reset.relightUniqueDeferredColumns == 0 &&
               reset.relightOtherDeferred == 0,
           "visibility reset clears attempt and relight attribution");
  }

  {
    UChunkRenderDemandStore samples;
    const glm::ivec3 air(2, -3, 1);
    samples.RequestLightSample(air, 0, 0, 0);
    Expect(samples.HasLightSampleDemand(air, 0, 0) &&
               !samples.HasLightSampleDemand(air, 0, 1) &&
               samples.Find(air)->incarnation == 0 &&
               !samples.Find(air)->has_settled_light,
           "AIR sample lease supports epoch/frame zero without geometry or "
           "physical readiness");
    samples.RequestLightSample(air, 0, 1, 4);
    const auto lease_id = samples.Find(air)->light_sample_lease.id;
    samples.BindIdentity(air, 0, 7);
    samples.NoteDemand(air, 3, 2, 0, 0, 0, 7);
    samples.RemoveGeometry(air);
    Expect(samples.Find(air) && samples.Find(air)->incarnation == 0 &&
               samples.Find(air)->desired_geom_rev == 0 &&
               samples.Find(air)->light_sample_lease.id == lease_id &&
               samples.HasLightSampleDemand(air, 0, 5),
           "geometry admission and eviction preserve a live independent sample "
           "lease");
    samples.BindIdentity(air, 0, 8);
    Expect(samples.Find(air)->light_sample_lease.id == lease_id,
           "geometry re-admission preserves the same consumer generation");
    samples.RemoveGeometry(air);
    samples.RequestLightSample(air, 0, 2, 1);
    Expect(samples.GetLightSampleQueueSize() == 1 &&
               samples.HasLightSampleDemand(air, 0, 5),
           "coalescing does not duplicate work or shorten another consumer's "
           "lease");
    size_t calls = 0;
    auto scan = samples.DrainLightSampleDemands(0, 3, 10,
                                                [&](glm::ivec3 c)
                                                {
                                                  ++calls;
                                                  samples.RequestLightSample(
                                                      c, 0, 3, 2);
                                                });
    Expect(calls == 1 && scan.active == 1 && scan.visited == 1 &&
               samples.GetLightSampleQueueSize() == 1,
           "callbacks may renew demand without repeated visitation in one "
           "bounded drain");
    scan =
        samples.DrainLightSampleDemands(0, 6, 1, [&](glm::ivec3) { ++calls; });
    Expect(scan.expired == 1 && calls == 1 && !samples.Find(air) &&
               samples.GetLightSampleQueueSize() == 0,
           "expired AIR-only rows and producer work are retired together");
    samples.RequestLightSample(air, 1, 10, 10);
    const auto old_id = samples.Find(air)->light_sample_lease.id;
    samples.Remove(air);
    samples.RequestLightSample(air, 1, 10, 10);
    Expect(
        samples.Find(air)->light_sample_lease.id != old_id,
        "same-coordinate consumer reallocation needs a fresh queue identity");
    scan =
        samples.DrainLightSampleDemands(1, 10, 1, [&](glm::ivec3) { ++calls; });
    Expect(scan.stale == 1 && scan.active == 0 && calls == 1 &&
               samples.HasLightSampleDemand(air, 1, 10),
           "stale queued consumer cannot service or remove a replacement");
    samples.BindIdentity(air, 2, 9);
    Expect(!samples.HasLightSampleDemand(air, 1, 10) &&
               !samples.HasLightSampleDemand(air, 2, 10),
           "new world identity cannot inherit an older world's light consumer");
    samples.Clear();
    for (int x = 0; x < 5; ++x)
      samples.RequestLightSample({x, -3, 0}, 3, 0, 10);
    std::vector<int> visited;
    for (int i = 0; i < 5; ++i)
      samples.DrainLightSampleDemands(3, 0, 1, [&](glm::ivec3 c)
                                      { visited.push_back(c.x); });
    Expect(visited == std::vector<int>({0, 1, 2, 3, 4}),
           "bounded sample-demand producer visitation must be fair");
    scan = samples.DrainLightSampleDemands(3, 0, 3, [&](glm::ivec3)
                                           { samples.Clear(); });
    Expect(scan.visited == 1 && samples.GetLightSampleQueueSize() == 0,
           "a callback clearing the store must not invalidate drain traversal");
  }

  {
    cutum::UChunkRenderDemandStore priority;
    for (int x = 0; x < 64; ++x)
      priority.RequestLightSample({x, -3, 0}, 7, 0, 1000);
    const glm::ivec3 hot(-1, -3, 2);
    bool pending = true;
    int hot_calls = 0;
    std::vector<int> ordinary;
    const auto visit = [&](glm::ivec3 c)
    {
      if (c == hot)
        ++hot_calls;
      else
        ordinary.push_back(c.x);
    };
    const auto work = [&](glm::ivec3 c) { return c == hot && pending; };
    for (int n = 0; n < 32; ++n)
      priority.DrainLightSampleDemands(7, 0, 8, visit, work);
    ordinary.clear();
    for (uint64_t frame = 20; frame < 26; ++frame)
    {
      priority.RequestLightSample(hot, 7, frame, 8);
      const auto scan =
          priority.DrainLightSampleDemands(7, frame, 8, visit, work);
      Expect(hot_calls == int(frame - 19) && scan.visited <= 8 &&
                 scan.examined <= 32 && scan.fresh_active >= 1 &&
                 scan.fair_active >= 1,
             "new and still-pending field retries bypass ready backlog within "
             "unchanged visit budget");
    }
    auto copied = priority;
    int copied_hot = 0;
    copied.DrainLightSampleDemands(
        7, 25, 8, [&](glm::ivec3 c) { copied_hot += c == hot; }, work);
    Expect(copied_hot == 1 && priority.HasLightSampleDemand(hot, 7, 25),
           "copied producer queues rebuild their own stable iterator indices");
    pending = false;
    priority.RequestLightSample(hot, 7, 26, 8);
    priority.DrainLightSampleDemands(7, 26, 8, visit, work);
    Expect(hot_calls == 7,
           "completed field gets a final producer revalidation");
    const auto before = hot_calls;
    priority.DrainLightSampleDemands(7, 27, 8, visit, work);
    Expect(hot_calls == before, "completed field leaves the fresh lane instead "
                                "of consuming every foreground slot");
    ordinary.clear();
    for (int x = 0; x < 64; ++x)
      priority.RequestLightSample({1000 + x, -3, 0}, 7, 30, 100);
    for (int frame = 30; frame < 80; ++frame)
    {
      const glm::ivec3 arriving(1000 + frame, -3, 0);
      priority.RequestLightSample(arriving, 7, frame, 100);
      const auto scan = priority.DrainLightSampleDemands(
          7, frame, 8, visit, [](glm::ivec3 c) { return c.x >= 1000; });
      Expect(scan.visited <= 8 && scan.examined <= 32,
             "continuous fresh arrivals keep producer and bookkeeping budgets "
             "bounded");
    }
    for (int x = 0; x < 64; ++x)
      Expect(std::find(ordinary.begin(), ordinary.end(), x) != ordinary.end(),
             "continuous pending arrivals cannot starve ordinary lease "
             "revalidation");
    cutum::UChunkRenderDemandStore mutation;
    mutation.RequestLightSample(hot, 9, 0, 100);
    const auto old_id = mutation.Find(hot)->light_sample_lease.id;
    const auto scan = mutation.DrainLightSampleDemands(
        9, 0, 8,
        [&](glm::ivec3 c)
        {
          mutation.Clear();
          mutation.RequestLightSample(c, 9, 0, 100);
        },
        [](glm::ivec3) { return true; });
    Expect(scan.visited == 1 && mutation.HasLightSampleDemand(hot, 9, 0) &&
               mutation.Find(hot)->light_sample_lease.id != old_id,
           "clear/replacement during fresh callback cannot visit or erase the "
           "new lease in the old drain");
    auto one = mutation;
    int calls = 0;
    for (int frame = 0; frame < 8; ++frame)
    {
      const auto single = one.DrainLightSampleDemands(
          9, frame, 1, [&](glm::ivec3) { ++calls; },
          [](glm::ivec3) { return true; });
      Expect(single.visited == 1 && single.examined <= 4,
             "one-slot pending retries retain their fresh ticket after lane "
             "deduplication");
    }
    Expect(calls == 8,
           "one-slot pending field is never dropped by fairness rotation");
    cutum::UChunkRenderDemandStore assigned;
    assigned = one;
    int assigned_calls = 0;
    assigned.DrainLightSampleDemands(
        9, 8, 1, [&](glm::ivec3) { ++assigned_calls; },
        [](glm::ivec3) { return true; });
    Expect(assigned_calls == 1 && one.HasLightSampleDemand(hot, 9, 8),
           "copy assignment also rebuilds independent queue cursor ownership");
    cutum::UChunkRenderDemandStore exceptional;
    exceptional.RequestLightSample(hot, 11, 0, 100);
    bool threw = false;
    try
    {
      exceptional.DrainLightSampleDemands(
          11, 0, 8,
          [](glm::ivec3) { throw std::runtime_error("producer unavailable"); },
          [](glm::ivec3) { return true; });
    }
    catch (const std::runtime_error &)
    {
      threw = true;
    }
    int after_throw = 0;
    exceptional.DrainLightSampleDemands(
        11, 1, 1, [&](glm::ivec3) { ++after_throw; },
        [](glm::ivec3) { return true; });
    Expect(threw && after_throw == 1,
           "throwing producer retains both fair ownership and pending retry");
    cutum::UChunkRenderDemandStore expired;
    expired.RequestLightSample(hot, 12, 0, 0);
    int expired_calls = 0;
    const auto expiration = expired.DrainLightSampleDemands(
        12, 1, 8, [&](glm::ivec3) { ++expired_calls; },
        [](glm::ivec3) { return true; });
    Expect(expiration.expired == 1 && !expired.Find(hot) &&
               expired_calls == 0 && expired.GetLightSampleQueueSize() == 0,
           "expired pending lease releases queue nodes without granting "
           "calculation authority");
    Expect(!priority.Find(hot) || !priority.Find(hot)->has_settled_light,
           "queue service and completion hints never manufacture physical "
           "light proof");
  }
  {
    std::vector<glm::ivec3> approach;
    const auto collect = [&](glm::ivec3 cell, glm::vec3 velocity,
                             cutum::WorldVerticalProfile profile = {})
    {
      approach.clear();
      const int count = cutum::VisitLightSampleApproach(
          cell, velocity, profile,
          [&](glm::ivec3 coord) { approach.push_back(coord); });
      Expect(count == static_cast<int>(approach.size()) &&
                 count <= cutum::kMaxLightSampleApproachSections,
             "motion footprint respects its fixed section visit bound");
      for (auto coord : approach)
        Expect(std::count(approach.begin(), approach.end(), coord) == 1,
               "motion footprint visits each section only once");
      return count;
    };
    Expect(collect({-3, -37, 39}, glm::vec3(0)) == 1 &&
               approach[0] == glm::ivec3(-1, -3, 2),
           "stationary negative-world consumer requests only its own section");
    Expect(collect({15, 1, 1}, {.01f, 0, 0}) == 2,
           "fractional forward movement near a voxel boundary primes next "
           "section");
    Expect(
        collect({16, 1, 1}, {-.01f, 0, 0}) == 2,
        "fractional backward movement primes previous section conservatively");
    Expect(collect({-3, -1, 39}, {0, -100, 0}) == 4 &&
               approach[0] == glm::ivec3(-1, -1, 2) &&
               std::find(approach.begin(), approach.end(),
                         glm::ivec3(-1, -3, 2)) != approach.end(),
           "fast fall primes the native missing AIR section before entry");
    Expect(collect(glm::ivec3(-1),
                   glm::vec3(std::numeric_limits<float>::max())) > 27,
           "extreme diagonal velocity remains bounded along its swept route");
    Expect(collect({1, 1, 1}, {std::numeric_limits<float>::quiet_NaN(),
                               std::numeric_limits<float>::infinity(),
                               -std::numeric_limits<float>::infinity()}) == 1,
           "nonfinite motion does not create invented future sections");
    Expect(collect({1, -65, 1}, {0, 100, 0}, {-61, 317}) == 13,
           "approach clips section visits to the actual vertical profile");
    Expect(collect({1, 1, 1}, glm::vec3(0), {1, 0}) == 0,
           "invalid world profile cannot produce motion demand");
    collect(
        {std::numeric_limits<int>::max(), 1, std::numeric_limits<int>::min()},
        {1000, 0, -1000});
    Expect(approach.size() == 1 &&
               approach[0].x ==
                   std::numeric_limits<int>::max() / cutum::CHUNK_SIZE &&
               approach[0].z ==
                   std::numeric_limits<int>::min() / cutum::CHUNK_SIZE,
           "integer world limits clamp prediction without wrapping");
  }
  if (gFails != 0)
  {
    std::fprintf(stderr, "chunk_render_demand_test failures=%d\n", gFails);
    return 1;
  }
  std::printf("chunk_render_demand_test OK\n");
  return 0;
}
