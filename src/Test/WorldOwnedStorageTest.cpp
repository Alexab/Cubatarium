#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Test/OrdinaryNewObservation.h"
#include "Test/ChunkDirtyStorageOwnerFixture.h"
#include "Test/WorldOwnedStorageFixture.h"
#include "Test/WorldInputsWorldBindingFixture.h"
#include "Test/WorldInputsSourceFixture.h"
#include "Test/RuntimeTextSourceFixture.h"
#include "Test/RuntimeTextTypedSourceFixture.h"
#include "Test/TwoWorldCatalogOwnerJoinFixture.h"
#include "Test/TerrainReadAdmissionSourceFixture.h"
#include "Test/TerrainSaveAdmissionSourceFixture.h"
#include "Test/TerrainIoInstallSourceFixture.h"
#include "Test/DirtyEditSourceFixture.h"
#include "Test/CooperativeTerrainBoundsSourceFixture.h"
#include "Test/CooperativeTerrainInputSourceFixture.h"
#include "Test/CooperativeTerrainDirectSourceFixture.h"
#include "Test/CooperativeTerrainWorkerSourceFixture.h"
#include "Test/CooperativeTerrainHandoffSourceFixture.h"
#include "Test/CooperativeTerrainLifecycleSourceFixture.h"
#include "Test/TerrainCreationSourceFixture.h"
#include "Test/TerrainDirectProducerSourceFixture.h"
#include "Test/DirectTerrainWorldSourceFixture.h"
#include "Test/ColumnRetentionOwnerSourceFixture.h"
#include "Test/ColumnInterestDomainFixture.h"
#include "Test/ColumnIndexedCoarseBoundsFixture.h"
#include "Test/ColumnMetadataOwnerSourceFixture.h"
#include "Test/ColumnMetadataQueueBoundFixture.h"
#include "Test/ColumnMetadataIoQueueBoundFixture.h"
#include "Test/DeferredColumnAdmissionFixture.h"
#include "Test/MarkerColumnAdmissionFixture.h"
#include "Test/TerrainSeedSealStorageFixture.h"
#include "Test/ColumnMetadataUnionFixture.h"
#include "Test/ColumnRetrySampleSourceFixture.h"
#include "Test/RelightCaptureInputDomainFixture.h"
#include "Test/RelightRequestAdmissionFixture.h"
#include "Test/ColumnRelightRetryHandoffFixture.h"
#include "Test/ColumnRelightIdBoundaryFixture.h"
#include "Test/ColumnRelightProducerBoundFixture.h"
#include "Test/ColumnTerrainBoundCoverageFixture.h"
#include "Test/ColumnTerrainPublicAdmissionFixture.h"
#include "Test/WorldGenWriteFootprintBoundFixture.h"
#include "Test/TerrainCreatorSourceLayoutFixture.h"
#include "Test/TerrainCreatorContextFixture.h"
#include "Test/TerrainCreatorGenerationContextFixture.h"
#include "Test/TerrainCreatorIoContextFixture.h"
#include "Test/TerrainCreatorIoAsyncFixture.h"
#include "Test/TerrainCreatorIoControlFixture.h"
#include "Test/TerrainCreatorCooperativeRecoveryFixture.h"
#include "Test/TerrainCreatorCooperativeDirectFixture.h"
#include "Test/TerrainCreatorCooperativeWorkerFixture.h"
#include "Test/TerrainCreatorCooperativeDiskFixture.h"
#include "Test/TerrainCreatorCooperativeDiskContextFixture.h"
#include "Test/TerrainCreatorPhysicsMinimumFixture.h"
#include "Test/TerrainCreatorPhysicsClosureFixture.h"
#include "Test/TerrainAdmittedBoundFixture.h"
#include "Test/TerrainQueuedConfigSourceFixture.h"
#include "Test/TerrainQueuedWriteInputFixture.h"
#include "Test/TerrainQueuedPublicationFixture.h"
#include "Test/TerrainUnscheduledGridFixture.h"
#include "Test/TerrainGridTextKeysFixture.h"
#include "Test/TerrainGridConfigurationFixture.h"
#include "Test/TerrainUnionFixture.h"
#include "Test/TerrainUnionProtocolFixture.h"
#include "Test/ColumnFiveSourceJoinFixture.h"
#include "Test/ColumnRecordBirthSourceFixture.h"
#include "Test/ColumnRecordWorldWritersFixture.h"
#include "Test/ColumnRecordWriterProvenanceFixture.h"
#include "Test/ColumnFlowRecordWriterFixture.h"
#include "Test/ColumnFlowActualWriterFixture.h"
#include "Test/ColumnCooldownStorageFixture.h"
#include "Test/ColumnFlowSourceContextFixture.h"
#include "Test/ColumnRecordSourceLifecycleFixture.h"
#include "Test/BoundaryRepairEnvelopeFixture.h"
#include "Test/FaceQueueStorageFixture.h"
#include "Test/TerrainQueueStorageFixture.h"
#include "Test/TerrainQueueIngressFixture.h"
#include "Test/TerrainQueueProfileFixture.h"
#include "Test/CatalogWorkerSourcesFixture.h"
#include "Test/BoundarySpatialDomainFixture.h"
#include "Test/BoundaryRepairOwnerPricingFixture.h"
#include "Test/ColumnCoordinatorSourceContextFixture.h"
#include "Test/ColumnCoordinatorRecordWriterFixture.h"
#include "Test/ColumnCoordinatorActualWriterFixture.h"
#include "Test/CoordinatorPhysicalWriterFixture.h"
#include "Test/CoordinatorPipelineWriterFixture.h"
#include "Test/DirtyMotionFixture.h"
#include "Test/DirtyDeferredFixture.h"
#include "Test/DirtyReconcileFixture.h"
#include "Test/DirtyRepairFixture.h"
#include "Test/DirtyRebuildFixture.h"
#include "Test/DirtyTraversalFixture.h"
#include "Test/DirtyTickFixture.h"
#include "Test/DirtyRetireFixture.h"
#include "Test/DirtyBackingFixture.h"
#include "Test/DirtyResidentFixture.h"
#include "Test/DirtyHistoryFixture.h"
#include "Test/DirtySettingsFixture.h"
#include "Test/CoordinatorCoverageWriterFixture.h"
#include "Test/BoundaryRepairPhysicalIngressFixture.h"
#include "Test/BoundaryRepairLifecycleFixture.h"
#include "Test/BoundaryRepairSurvivingLifecycleFixture.h"
#include "Test/ColumnRecordNativeWriterFixture.h"
#include "Test/MeshDependencyRetirementFixture.h"
#include "Test/RequiredFirstMeshFixture.h"
#include "Test/AsyncFirstMeshLightFixture.h"
#include "Test/FirstPaintRemeshFixture.h"
#include "Test/FocusRepairLifecycleFixture.h"
#include "Test/RelitPlannerFixture.h"
#include "Test/RelitTrustedStickyFixture.h"
#include "Test/RelitInvalidRestoreFixture.h"
#include "Test/RelitIoFinalizeFixture.h"
#include "Test/RelitIoLifecycleFixture.h"
#include "Test/SyncBakedRevisionDomainFixture.h"
#include "Test/Native/RelitGpuQueueReadiness.h"
#include "Test/RelitGpuRepairFixture.h"
#include "Test/RootSourceGlContext.h"
#include "World/Persistence/WorldPersistence.h"
#include <fstream>
#include <iostream>

namespace
{
void CheckPinnedRelightOrder()
{
  using namespace cutum;
  const glm::ivec2 pin(-15, 6), target(-15, 7), other(-14, 7);
  const glm::ivec2 pin_key = pin * CHUNK_SIZE;
  const glm::ivec2 target_key = target * CHUNK_SIZE;
  const glm::ivec2 other_key = other * CHUNK_SIZE;
  for (const bool priority : {false, true})
  {
    UWorldPersistence fifo;
    fifo.EnqueueTerrainColumnRelight(pin_key.x, pin_key.y, priority, -64, 15);
    fifo.EnqueueTerrainColumnRelight(target_key.x, target_key.y, !priority, -16, 63);
    fifo.EnqueueTerrainColumnRelight(other_key.x, other_key.y, true, 0, 31);
    fifo.SetRelightFifoPin(pin, true);
    for (int pass = 0; pass < 128; ++pass)
    {
      const auto key = pass % 2 ? other_key : target_key;
      if (!fifo.PrioritizeTerrainColumnRelight(key + glm::ivec2(1, 3)))
        throw std::runtime_error("existing relight target was not promoted");
      const auto sizes = fifo.GetTerrainRelightQueueSizes();
      if (sizes.fifo_entries != 3 || sizes.fifo_keys != 3)
        throw std::runtime_error("pinned relight promotion changed queue size: entries=" +
            std::to_string(sizes.fifo_entries) + " keys=" + std::to_string(sizes.fifo_keys));
      const auto head = fifo.GetTerrainColumnRelightQueueInfo(pin_key);
      const auto next = fifo.GetTerrainColumnRelightQueueInfo(key);
      if (!head.priority || head.queue_index != 0 || !next.priority || next.queue_index != 1 ||
          !head.y_band_defined || head.min_world_y != -64 || head.max_world_y != 15)
        throw std::runtime_error("relight pin lost its position or light interval");
    }
    if (!fifo.PrioritizeTerrainColumnRelight(target_key, /*pin_in_flight=*/true) ||
        fifo.GetTerrainColumnRelightQueueInfo(target_key).queue_index != 0 ||
        !fifo.PrioritizeTerrainColumnRelight(pin_key) ||
        fifo.GetTerrainColumnRelightQueueInfo(pin_key).queue_index != 0 ||
        fifo.GetPendingTerrainColumnRelightCount() != 3)
      throw std::runtime_error("in-flight or self promotion duplicated a relight key");
    fifo.CancelTerrainColumnRelight(pin_key);
    fifo.CancelTerrainColumnRelight(target_key);
    fifo.CancelTerrainColumnRelight(other_key);
    const auto empty = fifo.GetTerrainRelightQueueSizes();
    if (empty.fifo_entries || empty.fifo_keys)
      throw std::runtime_error("relight cancellation left a queue entry");
  }
}

void CheckFirstMeshRelightCompetition()
{
  using namespace cutum;
  const glm::ivec3 focus(-13, 0, 3);
  const glm::ivec2 waiting = glm::ivec2(-9, 6) * CHUNK_SIZE;
  const glm::ivec2 closer = glm::ivec2(-10, 6) * CHUNK_SIZE;
  UWorldPersistence fifo;
  for (int i = 0; i < 15; ++i)
    fifo.EnqueueTerrainColumnRelight((-15 + i % 5) * CHUNK_SIZE,
                                     (2 + i / 5) * CHUNK_SIZE, false, 0, 15);
  if (!fifo.EnqueueVisibleRelight(waiting.x, waiting.y, -16, 31, focus, 4, {}))
    throw std::runtime_error("could not queue first visible column");
  fifo.NoteVisibleFirstMeshRelight(waiting, 0, 15);

  // The next request is nearer. It should win the next slot without
  // repeatedly transferring the waiting first mesh to DeferredFar.
  for (int pass = 0; pass < 32; ++pass)
  {
    uint8_t outcome = 0;
    int victim = -1;
    if (!fifo.EnqueueVisibleRelight(closer.x, closer.y, 0, 15, focus, 4, {},
                                    &outcome, &victim))
      throw std::runtime_error("could not queue nearer visible column");
    const auto prior = fifo.GetTerrainColumnRelightQueueInfo(waiting);
    const auto head = fifo.GetTerrainColumnRelightQueueInfo(closer);
    const auto sizes = fifo.GetTerrainRelightQueueSizes();
    if (!prior.keyed || !prior.in_deque || prior.deferred_far || !prior.priority ||
        !prior.y_band_defined || prior.min_world_y != -16 || prior.max_world_y != 31 ||
        !head.priority || head.queue_index != 0 || outcome != 9 || victim != -1 ||
        sizes.fifo_entries != 17 || sizes.fifo_keys != 17 || sizes.deferred_columns)
      throw std::runtime_error("visible relight displaced despite available reserve: fifo=" +
          std::to_string(sizes.fifo_entries) + " victim=" + std::to_string(victim) +
          " deferred=" + std::to_string(prior.deferred_far));
    fifo.CancelTerrainColumnRelight(closer);
  }
  // A non-visible column at the same distance can still make room.
  const glm::ivec2 ordinary = glm::ivec2(-9, 2) * CHUNK_SIZE;
  fifo.EnqueueTerrainColumnRelight(ordinary.x, ordinary.y, true, -32, 63);
  int victim = -1;
  if (!fifo.EnqueueVisibleRelight(closer.x, closer.y, 0, 15, focus, 4, {},
                                  nullptr, &victim) || victim != 4 ||
      !fifo.GetTerrainColumnRelightQueueInfo(waiting).in_deque)
    throw std::runtime_error("visible relight displaced instead of ordinary peer");
  const auto displaced = fifo.GetTerrainColumnRelightQueueInfo(ordinary);
  if (!displaced.deferred_far || displaced.keyed || !displaced.y_band_defined ||
      displaced.min_world_y != -32 || displaced.max_world_y != 63)
    throw std::runtime_error("displaced peer lost deferred light coverage");

  // Fill the eight shared reserve slots. A closer request must still be
  // admitted by displacing the farther first mesh once the reserve is full.
  fifo.CancelTerrainColumnRelight(closer);
  for (int i = 0; i < 8; ++i)
  {
    const glm::ivec2 key = glm::ivec2(-15 + i % 4, i < 4 ? 1 : 5) * CHUNK_SIZE;
    if (!fifo.EnqueueVisibleRelight(key.x, key.y, 0, 15, focus, 4, {}))
      throw std::runtime_error("could not fill shared relight reserve");
  }
  if (fifo.GetPendingTerrainColumnRelightCount() != 24 ||
      !fifo.EnqueueVisibleRelight(closer.x, closer.y, 0, 15, focus, 4, {},
                                  nullptr, &victim) || victim != 4 ||
      fifo.GetPendingTerrainColumnRelightCount() != 24 ||
      !fifo.GetTerrainColumnRelightQueueInfo(waiting).deferred_far)
    throw std::runtime_error("first mesh blocked nearer work at the reserve limit");
}

void CheckReservedFirstMeshRelightRetry()
{
  using namespace cutum;
  const glm::ivec3 focus(-12, 0, 3);
  const glm::ivec2 key = glm::ivec2(-16, 4) * CHUNK_SIZE;
  UWorldPersistence fifo;
  for (int i = 0; i < 24; ++i)
    fifo.EnqueueTerrainColumnRelight((-14 + i % 5) * CHUNK_SIZE,
                                     (1 + i / 5) * CHUNK_SIZE, false, 0, 15);
  fifo.TrimFarRelightFifoFarthest(focus, 24);
  if (!fifo.EnqueueVisibleRelight(key.x, key.y, -64, 96, focus, 4, {}) ||
      !fifo.GetTerrainColumnRelightQueueInfo(key).deferred_visible)
    throw std::runtime_error("could not reserve visible first mesh");
  fifo.NoteVisibleFirstMeshRelight(key, 16, 31);

  // The new upper range still needs an owner until the next visible demand
  // transfers it into the reservation.
  fifo.EnqueueTerrainColumnRelight(key.x, key.y, true, 97, 319);
  if (!fifo.GetTerrainColumnRelightQueueInfo(key).deferred_far ||
      !fifo.EnqueueVisibleRelight(key.x, key.y, 16, 31, focus, 4, {}))
    throw std::runtime_error("uncovered relight range lost before transfer");
  for (int pass = 0; pass < 32; ++pass)
  {
    const bool whole = pass % 2 == 0;
    fifo.EnqueueTerrainColumnRelight(key.x + 1, key.y + 3, whole,
                                     whole ? -64 : 0, whole ? 319 : 15);
    const auto owner = fifo.GetTerrainColumnRelightQueueInfo(key);
    const auto sizes = fifo.GetTerrainRelightQueueSizes();
    if (owner.keyed || !owner.deferred_visible || owner.deferred_far ||
        !owner.y_band_defined || owner.min_world_y != -64 || owner.max_world_y != 319 ||
        sizes.deferred_columns || sizes.visible_reservations != 1 ||
        sizes.fifo_keys != 24 || sizes.fifo_entries != 24)
      throw std::runtime_error("covered first mesh retry duplicated the reservation: far=" +
          std::to_string(sizes.deferred_columns) + " visible=" +
          std::to_string(sizes.visible_reservations));
  }

  // Replacing a reserved target must preserve the whole merged interval.
  for (int i = 0; i < 7; ++i)
    if (!fifo.EnqueueVisibleRelight((-15 + i) * CHUNK_SIZE, 6 * CHUNK_SIZE,
                                   0, 15, focus, 4, {}))
      throw std::runtime_error("could not fill visible reservations");
  uint8_t outcome = 0;
  if (!fifo.EnqueueVisibleRelight(-10 * CHUNK_SIZE, 5 * CHUNK_SIZE,
                                  0, 15, focus, 4, {}, &outcome) || outcome != 14)
    throw std::runtime_error("could not replace reserved first mesh");
  const auto displaced = fifo.GetTerrainColumnRelightQueueInfo(key);
  if (displaced.deferred_visible || !displaced.deferred_far || !displaced.y_band_defined ||
      displaced.min_world_y != -64 || displaced.max_world_y != 319)
    throw std::runtime_error("replaced reservation lost merged relight range");

  fifo.CancelTerrainColumnRelight(glm::ivec2(-10, 5) * CHUNK_SIZE);
  if (!fifo.EnqueueVisibleRelight(key.x, key.y, 16, 31, focus, 4, {}))
    throw std::runtime_error("could not restore displaced reservation");
  const auto restored = fifo.GetTerrainColumnRelightQueueInfo(key);
  if (!restored.deferred_visible || restored.deferred_far ||
      !restored.y_band_defined || restored.min_world_y != -64 ||
      restored.max_world_y != 319)
    throw std::runtime_error("readmission lost merged relight range");
}

nlohmann::json CheckStickyRemeshOrderStorage()
{
  struct Hash
  {
    size_t operator()(glm::ivec2 key) const { return static_cast<size_t>(key.x); }
  };
  using Columns = cutum::StickyRemeshColumns<Hash>;
  const auto require = [](bool condition, const char *message) {
    if (!condition)
      throw std::runtime_error(message);
  };
  const glm::ivec2 added(8, 0);
  const auto fill = [](Columns &columns) {
    for (int x = 0; x < 8; ++x)
      columns.Insert({x, 0});
  };
  size_t attempted_requests = 0;
  size_t before_bytes = 0;
  size_t after_bytes = 0;
  {
    observation::Scope measured;
    Columns columns;
    fill(columns);
    before_bytes = columns.RequestedStorage().requested;
    require(columns.RequestedStorage().supported && before_bytes == observation::State.live,
            "sticky order/index requests match the observed initial owner");
    const auto before = observation::State.attempts;
    require(columns.Insert(added), "new sticky key is admitted");
    attempted_requests = observation::State.attempts - before;
    after_bytes = columns.RequestedStorage().requested;
    require(attempted_requests >= 2 && after_bytes == observation::State.live,
            "sticky order/index requests match retained storage after insertion");
  }
  for (size_t cutoff = 0; cutoff < attempted_requests; ++cutoff)
  {
    observation::Scope measured;
    Columns columns;
    fill(columns);
    observation::State.fail_after = observation::State.attempts + cutoff;
    bool refused = false;
    try { columns.Insert(added); } catch (const std::bad_alloc &) { refused = true; }
    observation::State.fail_after = SIZE_MAX;
    require(refused && columns.size() == 8 && columns.count(added) == 0 &&
                columns.RequestedStorage().requested == observation::State.live,
            "sticky admission refusal preserves existing keys and exact retained requests");
    const auto before = observation::State.attempts;
    observation::State.fail_after = before;
    bool exact_order = true;
    for (int x = 0; x < 8; ++x)
    {
      const auto key = columns.RotateFront();
      const auto removed = columns.erase(key);
      exact_order = exact_order && key == glm::ivec2(x, 0) && removed == 1;
    }
    const auto after = observation::State.attempts;
    const auto retained = columns.RequestedStorage().requested;
    observation::State.fail_after = SIZE_MAX;
    require(exact_order && before == after && columns.empty() && retained == observation::State.live,
            "sticky rotation, erase and observation do not allocate");
    require(columns.Insert(added) && columns.RotateFront() == added,
            "retry publishes the same exact sticky key after refusal");
  }
  return {{"initial_requested_bytes", before_bytes}, {"grown_requested_bytes", after_bytes},
          {"refused_admission_prefixes", attempted_requests}, {"allocation_free_rotation_and_erase", true}};
}
} // namespace

#include "Test/PublicationOwnersFixture.h"
int main(int argc,char **argv){
  using namespace cutum;using Json=nlohmann::json;
  const auto require=[](bool b,const char *s){if(!b)throw std::runtime_error(s);};
  try{
    if(argc==3&&std::string(argv[1])=="--publication-owners")
      return TestPublicationOwners(argv[2]);
    if(argc==4&&std::string(argv[1])=="--dirty-backing")
    {
      const auto result=ChunkMeshCaptureAdmissionTestAccess::DirtyBacking();
      std::ofstream out(argv[3]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==4&&std::string(argv[1])=="--dirty-retire")
    {
      const auto selected=std::stoi(argv[2]);
      RootSourceGlContext context(selected==36?4:3,3);RefreshRenderBackendCapsFromGl();
      const auto result=ChunkMeshCaptureAdmissionTestAccess::DirtyRetire(selected);
      std::ofstream out(argv[3]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==4&&std::string(argv[1])=="--dirty-resident")
    {
      const auto selected=std::stoi(argv[2]);
      RootSourceGlContext context(selected==36?4:3,3);RefreshRenderBackendCapsFromGl();
      const auto result=ChunkMeshCaptureAdmissionTestAccess::DirtyResident(selected);
      std::ofstream out(argv[3]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==4&&std::string(argv[1])=="--dirty-history")
    {
      const auto selected=std::stoi(argv[2]);
      RootSourceGlContext context(selected==36?4:3,3);RefreshRenderBackendCapsFromGl();
      const auto result=ChunkMeshCaptureAdmissionTestAccess::DirtyHistory(selected);
      std::ofstream out(argv[3]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==4&&std::string(argv[1])=="--dirty-settings")
    {
      const auto selected=std::stoi(argv[2]);
      RootSourceGlContext context(selected==36?4:3,3);RefreshRenderBackendCapsFromGl();
      const auto result=ChunkMeshCaptureAdmissionTestAccess::DirtySettings(selected);
      std::ofstream out(argv[3]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==4&&std::string(argv[1])=="--dirty-tick")
    {
      const auto selected=std::stoi(argv[2]);
      RootSourceGlContext context(selected==36?4:3,3);RefreshRenderBackendCapsFromGl();
      const auto result=RunDirtyTick(selected);
      std::ofstream out(argv[3]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--dirty-traversal")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=RunDirtyTraversal();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--dirty-repairs")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=ChunkMeshCaptureAdmissionTestAccess::RepairDrains();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--dirty-deferred")
    {
      const auto result=ChunkMeshCaptureAdmissionTestAccess::DeferredRemesh();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out?0:1;
    }
    if(argc==4&&std::string(argv[1])=="--dirty-rebuild")
    {
      const auto selected=std::stoi(argv[2]);
      RootSourceGlContext context(selected==36?4:3,3);RefreshRenderBackendCapsFromGl();
      const auto result=ChunkMeshCaptureAdmissionTestAccess::DirtyRebuild(selected);
      std::ofstream out(argv[3]);out<<result.dump(2)<<'\n';return out?0:1;
    }
    if(argc==4&&std::string(argv[1])=="--dirty-reconcile")
    {
      const auto selected=std::stoi(argv[2]);
      RootSourceGlContext context(selected==36?4:3,3);RefreshRenderBackendCapsFromGl();
      const auto result=ChunkMeshCaptureAdmissionTestAccess::Reconcile(selected);
      std::ofstream out(argv[3]);out<<result.dump(2)<<'\n';return out?0:1;
    }
    if(argc==4&&std::string(argv[1])=="--dirty-motion")
    {
      const auto selected=std::stoi(argv[2]);
      RootSourceGlContext context(selected==36?4:3,3);RefreshRenderBackendCapsFromGl();
      const auto result=RunDirtyMotion(selected);
      std::ofstream out(argv[3]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--dirty-edit-source")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=RunDirtyEditSource();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-cooldown-storage")
    {
      const auto result=cutum::ColumnCooldownStorageProbe::Run();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==7&&std::string(argv[1])=="--relit-gpu-repair")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::relit_gpu_repair_fixture::Run(argv[2],argv[3],argv[4],std::stoi(argv[5]));
      std::ofstream out(argv[6]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--relit-open-sky-handoff")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::RelitGpuQueueReadiness::Run("normal","full",true,false,true);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--relit-open-sky-partial-column")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::RelitGpuQueueReadiness::Run("normal","full",true,true);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out?0:1;
    }
    if(argc==4&&std::string(argv[1])=="--relit-open-sky-readiness")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::RelitGpuQueueReadiness::Run("normal",argv[2],true);
      std::ofstream out(argv[3]);out<<result.dump(2)<<'\n';return out?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--relit-gpu-readiness")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::RelitGpuQueueReadiness::Run(argv[2],argv[3]);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--relit-world-isolation")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::relit_planner_fixture::WorldIsolation(argv[2],argv[3]);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--relit-planner-state")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::relit_planner_fixture::Diagnose(argv[2],argv[3]);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out?0:1;
    }
    if(argc==4&&std::string(argv[1])=="--sync-baked-revision-domain")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::sync_baked_revision_domain_fixture::Run(argv[2]);
      std::ofstream out(argv[3]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==4&&std::string(argv[1])=="--relit-io-lifecycle")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::relit_io_lifecycle_fixture::Run(argv[2],argv[3]);
      std::ofstream out(argv[3]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--relit-io-finalize")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::relit_io_finalize_fixture::Run(argv[2],std::stoi(argv[3]),argv[4]);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==4&&std::string(argv[1])=="--relit-invalid-restore")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::relit_invalid_restore_fixture::Run(argv[2],argv[3]);
      std::ofstream out(argv[3]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==6&&std::string(argv[1])=="--relit-trusted-sticky")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::relit_trusted_sticky_fixture::Run(argv[2],argv[3],std::stoi(argv[4]),argv[5]);
      std::ofstream out(argv[5]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==6&&std::string(argv[1])=="--relit-planner")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::relit_planner_fixture::Run(argv[2],argv[3],std::stoi(argv[4]));
      std::ofstream out(argv[5]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==6&&std::string(argv[1])=="--focus-repair-lifecycle")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::focus_repair_lifecycle_fixture::Run(argv[2],argv[3],std::stoi(argv[4]));
      std::ofstream out(argv[5]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==4&&std::string(argv[1])=="--first-paint-remesh")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::first_paint_remesh_fixture::Run(argv[2]);
      std::ofstream out(argv[3]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==4&&std::string(argv[1])=="--async-first-mesh-light")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::async_first_mesh_light_fixture::Run(argv[2]);
      std::ofstream out(argv[3]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==4&&std::string(argv[1])=="--physics-immediate")
    {
      RootSourceGlContext context;
      RefreshRenderBackendCapsFromGl();
      const auto result=cutum::required_first_mesh_fixture::PhysicsImmediate(argv[2]);
      std::ofstream out(argv[3]);
      out<<result.dump(2)<<std::endl;
      return out&&result["status"]=="PASS"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--required-first-mesh")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::required_first_mesh_fixture::Run(argv[2],std::stoi(argv[3]));
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--mesh-dependency-retirement")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::mesh_dependency_retirement_fixture::Run(argv[2],std::stoi(argv[3]));
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-coordinator-satisfied-ack-controls")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::coordinator_coverage_writer_fixture::RunSatisfiedAckControls();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-coordinator-repair-consumer-refusal-control")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::coordinator_coverage_writer_fixture::RunRepairConsumerRefusalControl();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-coordinator-coverage-recovery-controls")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::coordinator_coverage_writer_fixture::RunRejectedRecoveryControls();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--column-coordinator-coverage-writer")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::coordinator_coverage_writer_fixture::Run(std::stoi(argv[2]),std::stoi(argv[3]));
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&(std::string(argv[1])=="--column-coordinator-pipeline-writer"||std::string(argv[1])=="--dirty-delivery-writer"))
    {
      const auto selected=std::stoi(argv[2]);RootSourceGlContext context(selected==36?4:3,3);RefreshRenderBackendCapsFromGl();
      const auto result=cutum::coordinator_pipeline_writer_fixture::Run(selected,std::stoi(argv[3]),std::string(argv[1])=="--dirty-delivery-writer");
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-coordinator-legacy-readiness-controls")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::coordinator_physical_writer_fixture::RunLegacyReadinessControls();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--column-coordinator-physical-writer")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::coordinator_physical_writer_fixture::Run(std::stoi(argv[2]),std::stoi(argv[3]));
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==6&&std::string(argv[1])=="--column-record-native-writer")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunNativeRecordWriter(argv[5],argv[2],argv[3],std::stoi(argv[4]));
      std::ofstream out(argv[5]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--column-coordinator-consumer-hold")
    {
      const int selected=std::stoi(argv[2]);
      if(selected!=0&&selected!=1&&selected!=3&&selected!=4)return 2;
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::coordinator_actual_writer_fixture::Run(selected,std::stoi(argv[3]),true,true,true,true,true,true,false,true,true);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--column-coordinator-consumer-edit-halo")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::coordinator_actual_writer_fixture::Run(std::stoi(argv[2]),std::stoi(argv[3]),true,true,true,true,true,true,true,true,true,true);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--column-coordinator-consumer-admission")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::coordinator_actual_writer_fixture::Run(std::stoi(argv[2]),std::stoi(argv[3]),true,true,true,true,true,true,true,true,true);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--column-coordinator-consumer-delivery")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::coordinator_actual_writer_fixture::Run(std::stoi(argv[2]),std::stoi(argv[3]),true,true,true,true,true,true,true,true);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--column-coordinator-consumer-peer-edit")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::coordinator_actual_writer_fixture::Run(std::stoi(argv[2]),std::stoi(argv[3]),true,true,true,true,true,true,true);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--column-coordinator-consumer-worker")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::coordinator_actual_writer_fixture::Run(std::stoi(argv[2]),std::stoi(argv[3]),true,true,true,true,true,true);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--column-coordinator-consumer-context")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::coordinator_actual_writer_fixture::Run(std::stoi(argv[2]),std::stoi(argv[3]),true,true,true,true,true);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--column-coordinator-consumer-binding")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::coordinator_actual_writer_fixture::Run(std::stoi(argv[2]),std::stoi(argv[3]),true,true,true,true);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--column-coordinator-consumer-drain")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::coordinator_actual_writer_fixture::Run(std::stoi(argv[2]),std::stoi(argv[3]),true,true,true);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--column-coordinator-consumer-aligned")
    {
      const auto result=cutum::coordinator_actual_writer_fixture::Run(std::stoi(argv[2]),std::stoi(argv[3]),true,true);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--column-coordinator-consumer-observe")
    {
      const auto result=cutum::coordinator_actual_writer_fixture::Run(std::stoi(argv[2]),std::stoi(argv[3]),true);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--column-coordinator-record-writers-case")
    {
      const auto result=cutum::coordinator_actual_writer_fixture::Run(std::stoi(argv[2]),std::stoi(argv[3]));
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';
      return !out||result["status"]=="FAIL"?1:(result.value("implemented",false)?0:2);
    }
    if(argc==3&&std::string(argv[1])=="--column-coordinator-record-writers")
    {
      const auto result=cutum::coordinator_actual_writer_fixture::Run(-1);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';
      return !out||result["status"]=="FAIL"?1:(result["status"]=="PASS_ALL51_OPERATIONS_REQUIRES_ORIGINAL_CUTOFFS_AND_FULL_B05"?0:2);
    }
    if(argc==3&&std::string(argv[1])=="--column-coordinator-birth-baseline")
    {
      const auto result=cutum::coordinator_record_writer_fixture::RunBaseline();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-coordinator-source-contexts")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunCoordinatorSourceContexts(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&(std::string(argv[1])=="--column-record-source-lifecycle-baseline"||std::string(argv[1])=="--column-record-source-lifecycle"))
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunRecordSourceLifecycle(argv[2],std::string(argv[1])=="--column-record-source-lifecycle");
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--boundary-repair-surviving-lifecycle")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::boundary_repair_surviving_lifecycle_fixture::Run(argv[2],argv[3]);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"].get<std::string>().rfind("PASS",0)==0?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--boundary-repair-lifecycle")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::boundary_repair_lifecycle_fixture::Run(argv[2],argv[3]);
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"].get<std::string>().rfind("PASS",0)==0?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--boundary-repair-physical-ingress")
    {
      RootSourceGlContext context;RefreshRenderBackendCapsFromGl();
      const auto result=cutum::CoordinatorCoverageWriterProbe::RunBoundaryIngress(argv[2],std::stoi(argv[3]));
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"].get<std::string>().rfind("PASS",0)==0?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--catalog-worker-sources")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunCatalogWorkers(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]=="PASS"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-queue-profile")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunQueueProfile(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]=="PASS"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-queue-ingress")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunQueueIngress(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]=="PASS"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-queue-storage")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunQueueStorage();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]=="PASS"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--face-queue-storage")
    {
      const auto result=cutum::BoundaryRepairEnvelopeProbe::RunFaceStorage();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]=="PASS"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--boundary-repair-owner-pricing")
    {
      const auto result=cutum::BoundaryRepairEnvelopeProbe::RunPricing();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--boundary-spatial-domain")
    {
      const auto result=cutum::BoundaryRepairEnvelopeProbe::RunSpatial();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--boundary-repair-envelope")
    {
      const auto result=cutum::BoundaryRepairEnvelopeProbe::Run();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-flow-source-contexts")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunFlowSourceContexts(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-flow-record-writers")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunFlowRecordWriters(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--column-flow-record-writers-case")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunFlowRecordWriters(argv[4],std::stoi(argv[2]),std::stoi(argv[3]));
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-flow-birth-baseline")
    {
      const auto result=cutum::flow_record_writer_fixture::RunBaseline();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-record-writer-provenance")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunRecordWriterProvenance(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==5&&std::string(argv[1])=="--column-record-world-writers-case")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunWorldRecordWriters(argv[4],std::stoi(argv[2]),std::stoi(argv[3]));
      std::ofstream out(argv[4]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-record-world-writers")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunWorldRecordWriters(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-record-birth-source")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunRecordBirth(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-retry-sample-source")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunRetrySample(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-metadata-owner-source")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunMetadata(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-metadata-queue-bound")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunMetadataQueueBound(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-metadata-io-queue-bound")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunMetadataIoQueueBound(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-deferred-admission-bound")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunDeferredAdmission(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-marker-admission-bound")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunMarkerAdmission(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-metadata-producer-bound")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunMetadataUnion(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-context")
    {
      const auto result=cutum::RunTerrainCreatorContext(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-generation-context")
    {
      const auto result=cutum::TerrainCreatorGenerationContextProbe::Run(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-generation-refusal")
    {
      const auto result=cutum::TerrainCreatorGenerationContextProbe::Refusal();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-source-layout")
    {
      const auto result=cutum::ReadTerrainCreatorSourceLayout();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--worldgen-write-footprint-bound")
    {
      const auto result=cutum::RunWorldGenWriteFootprintBound();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-terrain-public-admission")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunTerrainPublicAdmission(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-terrain-bound-coverage")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunTerrainBoundCoverage(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--relight-request-admission")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunRelightRequestAdmission(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--relight-capture-input-domain")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunRelightCaptureInputDomain(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-relight-producer-bound")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunRelightProducerBound(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-relight-id-boundary")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunRelightIdBoundary(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-relight-retry-handoff")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunRelightRetryHandoff(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-indexed-coarse-bounds")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunIndexedCoarseBounds(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-interest-domain-bound")
    {
      const auto result=cutum::RunColumnInterestDomainBound();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-retention-owner-source")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunRetention(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-direct-handoff-source")
    {
      const auto result=cutum::CooperativeTerrainLifecycleSourceProbe::RunDirect(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-direct-producer-source")
    {
      const auto result=cutum::TerrainDirectProducerSourceProbe::Run(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creation-source")
    {
      Json result;try{result=cutum::TerrainCreationSourceProbe::Run();}
      catch(const std::exception &error){result={{"schema","terrain-creation-source-n13-i.v1"},{"status","FAIL"},{"exception",error.what()},{"N13_complete",false}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--cooperative-scratch-cleanup-rollback")
    {
      const auto result=cutum::CooperativeTerrainWorkerSourceProbe::ScratchCleanupRollback();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out?0:1;
    }
    if(argc==3&&(std::string(argv[1])=="--cooperative-scratch-release-refusal"||std::string(argv[1])=="--cooperative-scratch-destructor-refusal"))
    {
      const auto result=cutum::CooperativeTerrainWorkerSourceProbe::ScratchCleanupRefusal(std::string(argv[1])=="--cooperative-scratch-destructor-refusal");
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--cooperative-terrain-lifecycle-source")
    {
      Json result;try{result=cutum::CooperativeTerrainLifecycleSourceProbe::Run(argv[2]);}
      catch(const std::exception &error){result={{"schema","cooperative-terrain-lifecycle-k06.v1"},{"status","FAIL"},{"exception",error.what()},{"N12_complete",false}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--cooperative-terrain-handoff-source")
    {
      Json result;try{result=cutum::CooperativeTerrainHandoffSourceProbe::Run(argv[2]);}
      catch(const std::exception &error){result={{"schema","cooperative-terrain-handoff-k05.v1"},{"status","FAIL"},{"exception",error.what()},{"N12_complete",false}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--cooperative-terrain-worker-source")
    {
      Json result;try{result=cutum::CooperativeTerrainWorkerSourceProbe::Run(argv[2]);}
      catch(const std::exception &error){result={{"schema","cooperative-terrain-worker-k04.v1"},{"status","FAIL"},{"exception",error.what()},{"N12_complete",false}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--cooperative-terrain-direct-source")
    {
      Json result;try{result=cutum::CooperativeTerrainDirectSourceProbe::Run(argv[2]);}
      catch(const std::exception &error){result={{"schema","cooperative-terrain-direct-k03.v1"},{"status","FAIL"},{"exception",error.what()},{"N12_complete",false}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--cooperative-terrain-input-source")
    {
      Json result;
      try {result=cutum::CooperativeTerrainInputSourceProbe::Run(argv[2]);}
      catch(const std::exception &error){result={{"schema","cooperative-terrain-input-k02.v1"},{"status","FAIL"},{"exception",error.what()},{"N12_complete",false}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--cooperative-terrain-bounds-source")
    {
      Json result;
      try {result=cutum::CooperativeTerrainBoundsSourceProbe::Run(argv[2]);}
      catch(const std::exception &error){result={{"schema","cooperative-terrain-bounds-k01.v1"},{"status","FAIL"},{"exception",error.what()},{"N12_complete",false}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-io-default-owner-join")
    {
      Json result;
      try {result=cutum::TerrainIoInstallSourceProbe::RunDefaultOwnerJoin(argv[2]);}
      catch(const std::exception &error){result={{"schema","terrain-io-default-owner-join-n11.v1"},{"status","FAIL"},{"exception",error.what()},{"N11_complete",false}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-io-controls")
    {
      const auto result=cutum::TerrainIoInstallSourceProbe::RunCreatorIoControls(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-io-async")
    {
      const auto result=cutum::TerrainIoInstallSourceProbe::RunCreatorIoAsync(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--column-five-source-bound")
    {
      const auto result=cutum::CooperativeTerrainInputSourceProbe::RunFiveSourceJoin(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-union-protocol")
    {
      const auto result=cutum::CooperativeTerrainInputSourceProbe::RunTerrainUnionProtocol(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-union-source")
    {
      const auto result=cutum::CooperativeTerrainInputSourceProbe::RunTerrainUnion(argv[2],[](cutum::UWorld &world)->std::optional<uint64_t>{
        const auto *streaming=world.GetStreamingService();if(!streaming)return std::nullopt;const auto source=streaming->ReadTerrainAdmittedUnionSource(world);
        return streaming->IsTerrainAdmittedUnionSourceCurrent(world,source)?source.ColumnsUpper():std::nullopt;
      });
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-union-candidate")
    {
      const auto result=cutum::CooperativeTerrainInputSourceProbe::RunTerrainUnion(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&(std::string(argv[1])=="--terrain-grid-config-source"||std::string(argv[1])=="--terrain-grid-config-baseline"))
    {
      const auto result=cutum::CooperativeTerrainInputSourceProbe::RunGridConfiguration(argv[2],std::string(argv[1])=="--terrain-grid-config-baseline");
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&(std::string(argv[1])=="--terrain-grid-text-keys"||std::string(argv[1])=="--terrain-grid-text-keys-baseline"))
    {
      const auto result=cutum::CooperativeTerrainInputSourceProbe::RunGridTextKeys(argv[2],std::string(argv[1])=="--terrain-grid-text-keys-baseline");
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-unscheduled-grid-source")
    {
      const auto result=cutum::CooperativeTerrainInputSourceProbe::RunUnscheduledGrid(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-queued-input-publication")
    {
      const auto result=cutum::CooperativeTerrainWorkerSourceProbe::RunQueuedPublication(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-queued-write-input")
    {
      const auto result=cutum::RunTerrainQueuedWriteInput(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-queued-config-source")
    {
      const auto result=cutum::RunTerrainQueuedConfigSource();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-admitted-bound")
    {
      const auto result=cutum::TerrainAdmittedBoundProbe::Run();
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-physics-closure")
    {
      Json result;try{result=cutum::CooperativeTerrainInputSourceProbe::RunCreatorPhysicsClosure(argv[2]);}
      catch(const std::exception &error){result={{"status","FAIL"},{"exception",error.what()}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-physics-minimum")
    {
      Json result;try{result=cutum::RunTerrainCreatorPhysicsMinimum(argv[2]);}
      catch(const std::exception &error){result={{"status","FAIL"},{"exception",error.what()}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-cooperative-disk-contexts")
    {
      Json result;try{result=cutum::CooperativeTerrainInputSourceProbe::RunCreatorDiskContexts(argv[2]);}
      catch(const std::exception &error){result={{"status","FAIL"},{"exception",error.what()}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-cooperative-disk-recovery")
    {
      Json result;try{result=cutum::CooperativeTerrainInputSourceProbe::RunCreatorDiskRecovery(argv[2]);}
      catch(const std::exception &error){result={{"status","FAIL"},{"exception",error.what()}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-cooperative-disk-baseline")
    {
      Json result;try{result=cutum::CooperativeTerrainInputSourceProbe::RunCreatorDiskBaseline(argv[2]);}
      catch(const std::exception &error){result={{"status","FAIL"},{"exception",error.what()}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-cooperative-worker")
    {
      Json result;try{result=cutum::CooperativeTerrainWorkerSourceProbe::RunCreatorContexts(argv[2]);}
      catch(const std::exception &error){result={{"status","FAIL"},{"exception",error.what()}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-cooperative-direct")
    {
      Json result;try{result=cutum::CooperativeTerrainDirectSourceProbe::RunCreatorDirect(argv[2]);}
      catch(const std::exception &error){result={{"status","FAIL"},{"exception",error.what()}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-cooperative-direct-baseline")
    {
      Json result;try{result=cutum::CooperativeTerrainDirectSourceProbe::RunCreatorDirectBaseline(argv[2]);}
      catch(const std::exception &error){result={{"status","FAIL"},{"exception",error.what()}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-cooperative-recovery")
    {
      Json result;try{result=cutum::CooperativeTerrainWorkerSourceProbe::RunCreatorRecovery(argv[2]);}
      catch(const std::exception &error){result={{"status","FAIL"},{"exception",error.what()}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-io-delivery-layout")
    {
      const auto sizes=cutum::UAsyncChunkIO::ReadLoadDeliveryLayout();
      const Json result={{"status","MEASURED_IO_DELIVERY_LAYOUT_ONLY"},{"credit_bytes",sizes[0]},{"load_job_bytes",sizes[1]},
        {"load_result_bytes",sizes[2]},{"buffer_storage_bytes",sizes[3]},{"io_object_bytes",sizeof(cutum::UAsyncChunkIO)},
        {"slice_write_source_bytes",sizeof(cutum::TerrainSliceWriteSource)},
        {"slice_install_domain_bytes",sizeof(cutum::TerrainSliceInstallDomain)},
        {"read_source_value_bytes",sizeof(cutum::TerrainReadAdmissionSource)},
        {"ingress_source_value_bytes",sizeof(cutum::TerrainIngressSource)},
        {"scope_value_bytes",sizeof(cutum::TerrainCreationProducerScope)},
        {"base",cutum::ReadTerrainCreatorSourceLayout()}};
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-io-sync")
    {
      const auto result=cutum::TerrainIoInstallSourceProbe::RunCreatorIoSync(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-io-postinstall")
    {
      const auto result=cutum::TerrainIoInstallSourceProbe::RunCreatorIoPostInstall(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-io-install-prefixes")
    {
      const auto result=cutum::RunTerrainCreatorIoInstallPrefixes(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-creator-io-refusal")
    {
      const auto result=cutum::TerrainIoInstallSourceProbe::RunCreatorIoRefusal(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-io-install-source")
    {
      Json result;
      try {result=cutum::TerrainIoInstallSourceProbe::Run(argv[2]);}
      catch(const std::exception &error){result={{"schema","terrain-io-install-i06.v1"},{"status","FAIL"},{"exception",error.what()},{"N11_complete",false}};}
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--pool-producer-limits")
    {
      Json result;
      try { result = cutum::TerrainSaveAdmissionSourceProbe::PoolLimits(argv[2]); }
      catch(const std::exception &error) { result = {{"status", "FAIL"}, {"exception", error.what()}}; }
      std::ofstream out(argv[2]);
      out << result.dump(2) << '\n';
      return out && result["status"] == "PASS" ? 0 : 1;
    }
    if (argc == 3 && std::string(argv[1]) == "--terrain-seed-seal-storage")
    {
      const auto result = cutum::CooperativeTerrainLifecycleSourceProbe::RunSeedSealStorage();
      std::ofstream out(argv[2]);
      out << result.dump(2) << '\n';
      return out && result["status"] == "PASS" ? 0 : 1;
    }
    if(argc==3&&std::string(argv[1])=="--light-snapshot")
    {
      const auto samples=cutum::TerrainSaveAdmissionSourceProbe::LightSnapshots(std::string(argv[2])+".world");
      std::ofstream out(argv[2]);
      out<<samples.dump(2)<<std::endl;
      return out ? 0 : 1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-save-admission-source")
    {
      const auto result=cutum::TerrainSaveAdmissionSourceProbe::Run(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--terrain-read-admission-source")
    {
      const auto result=cutum::TerrainReadAdmissionSourceProbe::Run(argv[2]);
      std::ofstream out(argv[2]);out<<result.dump(2)<<'\n';return out&&result["status"]!="FAIL"?0:1;
    }
    if(argc==3&&std::string(argv[1])=="--dirty-storage-source")
      return chunk_dirty_storage_owner_fixture::Run(argv[2]);
    if(argc==3&&std::string(argv[1])=="--runtime-text-typed-source")
      return runtime_text_typed_source_fixture::Run(argv[2]);
    if(argc==3&&std::string(argv[1])=="--runtime-text-source")
      return runtime_text_source_fixture::Run(argv[2]);
    if(argc==3&&std::string(argv[1])=="--world-inputs-full-source")
      return world_inputs_source_fixture::RunFull(argv[2],world_inputs_world_binding_fixture::Run);
    if(argc==3&&std::string(argv[1])=="--world-inputs-source")
      return world_inputs_world_binding_fixture::Run(argv[2]);
    if(argc>1 && std::string(argv[1])=="--two-world-catalog-owner-join"){
      require(argc==3, "usage: --two-world-catalog-owner-join <new-report.json>");
      cutum::two_world_catalog_owner_join_fixture::Run(argv[2]);
      return 0;
    }
    if(argc>1 && std::string(argv[1])=="--column-light-reconciliation"){
      CheckPinnedRelightOrder();
      CheckFirstMeshRelightCompetition();
      CheckReservedFirstMeshRelightRetry();
      WorldOwnedStorageProbe::CheckRelightWorkerPressure();
      WorldOwnedStorageProbe::CheckFirstMeshBoundaryTurn();
      const auto receipt=WorldOwnedStorageProbe::ColumnLightReconciliation();
      const auto owner=WorldOwnedStorageProbe::HeldSectionPublication();
      std::cout<<Json({{"status","PASS"},{"column_light_reconciliation",receipt},
                       {"held_section_publication",owner},
                       {"sticky_order_storage",CheckStickyRemeshOrderStorage()}}).dump()<<'\n';return 0;
    }
    if(argc>1 && std::string(argv[1])=="--visual-admission-height-ranges"){
      const auto cases=WorldOwnedStorageProbe::VisualAdmissionHeightRanges();
      std::cout<<Json({{"status","PASS"},{"visual_admission_height_ranges",cases}}).dump()<<'\n';return 0;
    }
    auto definitions=MakePipelineStorageDefinitions();Json observations=Json::array();size_t prefixes{},checks{};bool queries=true;
    for(int image=0;image<2;++image){UWorldGenContentPinScope pin(WorldOwnedFixtureContent(image));
      for(size_t descriptor=0;descriptor<UWorldGeneratorRegistry::Count();++descriptor){
        UWorld world(nullptr,nullptr);WorldOwnedStorageProbe::Prepare(world,definitions,WorldOwnedFixtureSettings(descriptor));
        WorldOwnedStorageProbe::Rebuild(world);WorldOwnedStorageProbe::Spawn(world);WorldOwnedStorageProbe::Clear(world);
        size_t attempts{},cold{},active{},spawn{},peak{};
        {
          observation::Scope measured;WorldOwnedStorageProbe::Rebuild(world);WorldOwnedStorageProbe::Light(world,3);attempts=observation::State.attempts;
          const auto check=[&]{const auto source=WorldOwnedStorageProbe::Source(world);if(!(source.supported && source.Total()==observation::State.live)){
            std::cerr<<"descriptor="<<descriptor<<" image="<<image<<" model="<<source.Total()<<" actual="<<observation::State.live<<'\n';throw std::runtime_error("world ordinary request equality");}++checks;return source.Total();};
          cold=check();const auto cold_source=WorldOwnedStorageProbe::Source(world);
          const auto source_upper=BoundWorldOwnedStorageTransition(cold_source,WorldOwnedStorageProbe::TransitionInput(world),true);
          const auto before=observation::State.attempts;observation::State.fail_after=before;
          const auto query=WorldOwnedStorageProbe::Source(world);queries=queries && query.supported && before==observation::State.attempts;
          observation::State.fail_after=SIZE_MAX;WorldOwnedStorageProbe::Begin(world);active=check();WorldOwnedStorageProbe::End(world);require(check()==cold,"world cache retirement retains exact source");
          WorldOwnedStorageProbe::Spawn(world);spawn=check();peak=observation::State.peak;require(source_upper.supported && peak<=source_upper.additional_requests,"declared world construction/cache/spawn source upper");
          void *extra=::operator new(73);require(WorldOwnedStorageProbe::Source(world).Total()!=observation::State.live,"world unmodeled source request control");::operator delete(extra);
          WorldOwnedStorageProbe::Clear(world);require(!observation::State.live && !observation::State.blocks,"world selected source destruction0");
        }
        for(size_t prefix=0;prefix<attempts;++prefix){
          observation::Scope measured;WorldOwnedStorageProbe::Rebuild(world);WorldOwnedStorageProbe::Light(world,3);
          const auto old=WorldOwnedStorageProbe::Source(world);auto *identity=WorldOwnedStorageProbe::Generator(world);
          const auto before=observation::State.attempts;observation::State.fail_after=before+prefix;bool caught=false,generator_built=false;
          try{WorldOwnedStorageProbe::Rebuild(world);generator_built=true;WorldOwnedStorageProbe::Light(world,3);}catch(const std::bad_alloc&){caught=true;}
          observation::State.fail_after=SIZE_MAX;
          require(caught,"controlled world source request refused");
          // A final lighting replacement may fail after a successful generator
          // replacement;both states must still have exact,owned source storage.
          const auto after=WorldOwnedStorageProbe::Source(world);require(after.supported && after.Total()==observation::State.live,"world refusal retains exact owned source");
          if(!generator_built)require(WorldOwnedStorageProbe::Generator(world)==identity && after.generation.requests==old.generation.requests,"old generator identity and source preserved on failed construction");
          require(after.lighting==old.lighting && after.lighting_requests==old.lighting_requests,"old lighting survives refused replacement");
          WorldOwnedStorageProbe::Rebuild(world);WorldOwnedStorageProbe::Light(world,3);
          require(WorldOwnedStorageProbe::Source(world).Total()==observation::State.live,"same-input world source retry");
          const auto replacement_upper=BoundWorldOwnedStorageTransition(old,WorldOwnedStorageProbe::TransitionInput(world),true);
          require(replacement_upper.supported && observation::State.peak<=replacement_upper.additional_requests,"old/new world replacement source upper");
          WorldOwnedStorageProbe::Clear(world);require(!observation::State.live && !observation::State.blocks,"world refusal/retry source destruction0");++prefixes;
        }
        observations.push_back({{"descriptor",descriptor},{"image_mode",image},{"construction_attempts",attempts},{"cold",cold},{"active",active},{"spawn",spawn},{"peak",peak}});
      }
    }
    UWorld world(nullptr,nullptr);WorldOwnedStorageProbe::Clear(world);std::array<size_t,3> lighting{};
    for(int kind=1;kind<=3;++kind){observation::Scope measured;WorldOwnedStorageProbe::Light(world,kind);const auto source=WorldOwnedStorageProbe::Source(world);
      require(source.supported && source.lighting_kind==size_t(kind) && source.Total()==observation::State.live,"concrete lighting object/embedded overlap");lighting[kind-1]=source.Total();WorldOwnedStorageProbe::Clear(world);require(!observation::State.live,"lighting retirement0");}
    auto report=RunWorldOwnedStorageProbe();report["ordinary_observations"]=observations;report["ordinary_equality_checks"]=checks;
    report["ordinary_refusal_prefixes"]=prefixes;report["ordinary_query_allocate0"]=queries;report["ordinary_lighting_requests"]=lighting;report["selected_final_live"]=observation::State.live;
    require(queries,"world queries allocate0 under persistent refusal");std::ofstream out(argc>1?argv[1]:"world-owned-storage.json");out<<report.dump(2)<<'\n';require(bool(out),"world report write");std::cout<<report.dump()<<'\n';return 0;
  }catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}
