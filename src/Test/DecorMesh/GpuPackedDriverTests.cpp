#include "Test/DecorMesh/DecorMeshTestCommon.h"

namespace decor_mesh_test
{

#if defined(SECTION_LIGHT_BINDING_DRIVER)
void TestPackedSectionReplacement(cutum::UBlockRegistry &registry,
                                         const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  using Access = ChunkMeshCaptureAdmissionTestAccess;
  GLint major = 0, minor = 0, invocations = 0, bindings = 0;
  glGetIntegerv(GL_MAJOR_VERSION, &major);
  glGetIntegerv(GL_MINOR_VERSION, &minor);
  glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS, &invocations);
  glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &bindings);
  Expect(glGetError() == GL_NO_ERROR && (major > 4 || (major == 4 && minor >= 3)) &&
             invocations > 0 && bindings > 0, "section replacement needs packed compute");
  std::cout << "replacement_gl " << major << '.' << minor << " invocations=" << invocations
            << " bindings=" << bindings << std::endl;
  for (int mode = 0; mode < 3; ++mode)
    for (int phase = 0; phase < 3; ++phase)
    {
      auto &credits = UPipelineAdmission::Get();
      const auto baseline = credits.GpuPendingBytes();
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3){ return true; });
      const glm::ivec3 root(-1,-3,1), peer(-1,1,1);
      const auto point = [](glm::ivec3 key){ return key * CHUNK_SIZE + glm::ivec3(8); };
      world.SetBlock(point(root), kStone);
      world.SetBlock(point(peer), kStone);
      DeferredTestMesher backend;
      UChunkMeshCache cache;
      auto settings = MakeFrustumMeshSettings();
      settings.AsyncMeshing = settings.GpuPackedMeshing = true;
      settings.FrustumCulling = false;
      settings.Lighting = LightingMode::Flat;
      cache.SetRenderSettings(settings);
      cache.SetMesherBackend(&backend);
      cache.SetMeshRebuildFocus(root, 4, 1);
      Access::InitPacked(cache);
      const auto submit = [&](glm::ivec3 key) {
        cache.MarkDirtyPriority(key);
        UFlatLightingPipeline flat;
        flat.FillAllLoadedChunks(world);
        const auto *chunk = world.GetChunkManager().GetChunk(key);
        const auto revision = cache.GetChunkMeshRevision(key);
        const auto epoch = cache.GetCaptureStore().WorldEpoch();
        auto &demand = cache.GetRenderDemandStore();
        demand.NoteDemand(key,revision,chunk->GetLightFieldRevision(),0,1.0,epoch,chunk->GetIncarnation());
        demand.NoteLightCalculationSettled(key,epoch,chunk->GetIncarnation(),
            chunk->GetLightFieldRevision(),chunk->GetBlockIdRevision());
        auto snapshot = Access::CaptureForSchedule(cache,world,key,revision);
        Expect(snapshot && Access::AdmitCpuThenAdvanceReceiptFrame(cache,*snapshot,registry) &&
                   cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "section transfer worker");
        cache.DrainAsyncMeshResults(world,registry,8);
        Expect(cache.IsPendingGpuQueued(key) && cache.IsGpuExtractInFlight(key) &&
                   credits.GpuPendingBytes() > baseline, "charged queued section");
        return revision;
      };
      const auto first = world.GetChunkManager().GetChunk(root)->GetIncarnation();
      submit(root);
      const auto epoch = cache.GetCaptureStore().WorldEpoch();
      const auto rootBytes = credits.GpuPendingBytes() - baseline;
      if (phase)
      {
        auto &ticket = Access::KickOnly(cache,registry);
        Expect(ticket.awaitingCounters, "dispatched section awaits counters");
        if (phase == 2)
          Expect(Access::AdvancePackedToKicked(cache,registry), "emitted section has a fence");
      }
      const auto peerRevision = submit(peer);
      const auto both = credits.GpuPendingBytes();
      cache.RequestRemeshAfterApply(root);
      Access::ParkExistingRemesh(cache,root);
      Expect(cache.PrioritizeScreenRayRepair(root) && cache.HasScreenRayRepairPin(root) &&
                 cache.IsRemeshDeferred(root) && cache.GetPendingGpuAppliesCount() == 2 &&
                 both > baseline + rootBytes && cache.IsPendingGpuQueued(root) == !phase &&
                 Access::FreePackedSlots(cache) == (phase ? 1u : 2u), "two distinct section owners");
      if (mode == 0) cache.RemoveChunk(root);
      if (mode == 1) cache.RemoveColumn(root,-4,-2);
      if (mode == 2)
      {
        cache.MarkAllDirty();
        cache.GetRenderDemandStore().Clear();
        world.Clear();
      }
      else world.GetChunkManager().RemoveChunk(root);
      const bool retired = !cache.IsPendingGpuApply(root) && !cache.IsGpuExtractInFlight(root) &&
          !cache.HasInflightMeshBuild(root) && !cache.IsRemeshAfterApplyPending(root) &&
          !cache.IsRemeshDeferred(root) && !cache.IsChunkMeshDirty(root) &&
          !cache.HasScreenRayRepairPin(root) && !cache.PrioritizeScreenRayRepair(root) &&
          Access::FreePackedSlots(cache) == 2 && cache.GetPublishCount(root) == 0;
      const bool neighbor = mode == 2 ?
          cache.GetPendingGpuAppliesCount() == 0 && credits.GpuPendingBytes() == baseline :
          cache.GetPendingGpuAppliesCount() == 1 && cache.IsPendingGpuQueued(peer) &&
          cache.GetInflightSourceRevision(peer) == peerRevision &&
          credits.GpuPendingBytes() == both - rootBytes;
      std::cout << "replacement_boundary mode=" << mode << " phase=" << phase
                << " retired=" << retired << " neighbor=" << neighbor << std::endl;
      Expect(retired && neighbor && (cache.GetCaptureStore().WorldEpoch() != epoch) == (mode == 2),
             "range retirement preserves outside ownership");
      world.SetBlock(point(root) + glm::ivec3(1,0,0),kStone);
      const auto second = world.GetChunkManager().GetChunk(root)->GetIncarnation();
      Expect(mode == 2 || first != second, "local replacement gets new incarnation");
      const auto revision = submit(root);
      for (int n = 0; n < 8 && cache.GetPendingGpuAppliesCount(); ++n)
      {
        Access::DrainPacked(cache,world,registry);
        glFinish();
      }
      const auto published = [&](glm::ivec3 k,uint64_t rev) {
        return cache.GetPublishCount(k) == 1 && cache.GetChunkMeshRevision(k) == rev &&
            cache.IsPublishedMeshCurrentForInputs(k,world) && cache.GetGpuMeshPipeline()->HasGpuMesh(k) &&
            !cache.IsRemeshAfterApplyPending(k) && !cache.HasInflightMeshBuild(k);
      };
      const bool current = published(root,revision) && (mode == 2 ?
          cache.GetPublishCount(peer) == 0 : published(peer,peerRevision));
      const bool settled = !cache.HasPendingDirty() && !cache.GetPendingGpuAppliesCount() &&
          !cache.GetRemeshDeferredCount() && credits.GpuPendingBytes() == baseline &&
          glGetError() == GL_NO_ERROR;
      std::cout << "replacement_publish mode=" << mode << " phase=" << phase
                << " current=" << current << " settled=" << settled << std::endl;
      Expect(current && settled, "old packed work cannot publish over replacement");
    }
}

void TestOldGpuNewGpuOwner(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  for(int phase=0;phase<3;++phase) {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
    world.SetBlock({8,8,8},kStone);
    const glm::ivec3 root(0);
    DeferredTestMesher backend;
    UChunkMeshCache cache;
    auto settings=MakeFrustumMeshSettings();
    settings.AsyncMeshing=true; settings.GpuPackedMeshing=true;
    settings.FrustumCulling=false; settings.Lighting=LightingMode::Flat;
    cache.SetRenderSettings(settings); cache.SetMesherBackend(&backend);
    cache.SetMeshRebuildFocus(root,4,1);
    const auto capture=[&]() {
      UFlatLightingPipeline flat;flat.FillAllLoadedChunks(world);
      const auto *chunk=world.GetChunkManager().GetChunk(root);
      const auto epoch=cache.GetCaptureStore().WorldEpoch();
      auto &d=cache.GetRenderDemandStore();
      d.NoteDemand(root,cache.GetChunkMeshRevision(root),chunk->GetLightFieldRevision(),
          0,1.0,epoch,chunk->GetIncarnation());
      d.NoteLightCalculationSettled(root,epoch,chunk->GetIncarnation(),
          chunk->GetLightFieldRevision(),chunk->GetBlockIdRevision());
      return ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache,world,root);
    };
    cache.MarkDirtyPriority(root);
    ChunkMeshCaptureAdmissionTestAccess::QueuePacked(cache,capture(),registry);
    if(phase>0) {
      ChunkMeshCaptureAdmissionTestAccess::KickOnly(cache,registry);glFinish();
      if(phase==2) Expect(ChunkMeshCaptureAdmissionTestAccess::AdvancePackedToKicked(cache,registry),
          "old GPU reaches Kicked before new GPU owner");
    }
    world.SetBlock({12,8,8},kStone);
    cache.InvalidateInFlightMeshBuild(root);
    auto newer=capture();
    Expect(cache.GetCaptureStore().TryCommit(root,newer.sourceRevision,
        newer.sourceWorldEpoch,newer,nullptr),"new GPU owner retains current capture");
    Expect(ChunkMeshCaptureAdmissionTestAccess::AdmitCpuThenAdvanceReceiptFrame(cache,newer,registry) &&
        cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),"new GPU deferred result real worker completes");
    cache.DrainAsyncMeshResults(world,registry,8);
    Expect(cache.GetPendingGpuAppliesCount()==2,"old and new GPU pending owners coexist before retirement");
    std::vector<int> held;
    // New FirstMesh is at queue front: kick it, then retire the old tail.
    ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache,world,registry);
    const bool pending=cache.GetPendingGpuAppliesCount()==1;
    const bool preserved=cache.GetCaptureStore().TryGet(world,root,newer.sourceRevision).has_value() &&
        !cache.IsChunkMeshDirty(root) && !cache.IsRemeshAfterApplyPending(root) &&
        (pending ? cache.GetInflightSourceRevision(root)==newer.sourceRevision &&
                       cache.IsGpuExtractInFlight(root) && cache.IsPendingGpuApply(root)
                 : cache.IsPublishedMeshCurrentForInputs(root,world));
    if(!preserved) std::cout<<"new_gpu_boundary pending="<<cache.GetPendingGpuAppliesCount()
        <<" active="<<cache.GetInflightSourceRevision(root)<<" expected="<<newer.sourceRevision
        <<" capture="<<cache.GetCaptureStore().TryGet(world,root,newer.sourceRevision).has_value()
        <<" dirty="<<cache.IsChunkMeshDirty(root)<<" raa="<<cache.IsRemeshAfterApplyPending(root)
        <<" extract="<<cache.IsGpuExtractInFlight(root)<<" indexed="<<cache.IsPendingGpuApply(root)<<'\n';
    ChunkMeshCaptureAdmissionTestAccess::ReleaseHeldPackedSlots(cache,held);
    for(int n=0;n<8 && cache.GetPendingGpuAppliesCount();++n) {
      ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache,world,registry);glFinish();
    }
    const bool current=cache.IsPublishedMeshCurrentForInputs(root,world) &&
        cache.GetGpuMeshPipeline()->HasGpuMesh(root) && cache.GetPublishCount(root)==1 &&
        !cache.HasPendingDirty() && !cache.IsRemeshAfterApplyPending(root);
    std::cout<<"old_gpu_new_gpu phase="<<phase<<" preserved="<<preserved<<" current="<<current<<'\n';
    Expect(preserved && current,"old GPU retirement preserves newer actual GPU owner and publication");
  }
}

void TestOldGpuNewCpuOwner(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions,
                                  bool settings_switch)
{
  using namespace cutum;
  for (int phase=0; phase<3; ++phase)
    for (const bool edit : {false,true})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
    world.SetBlock({8,8,8},kStone);
    const glm::ivec3 root(0);
    GatedPhysicalMesher mesher;
    UChunkMeshCache cache;
    auto settings=MakeFrustumMeshSettings();
    settings.AsyncMeshing=true; settings.GpuPackedMeshing=true;
    settings.FrustumCulling=false; settings.Lighting=LightingMode::Flat;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    cache.SetMeshRebuildFocus(root,4,1);
    const auto capture=[&]() {
      UFlatLightingPipeline flat; flat.FillAllLoadedChunks(world);
      const auto *chunk=world.GetChunkManager().GetChunk(root);
      const auto epoch=cache.GetCaptureStore().WorldEpoch();
      const auto revision=cache.GetChunkMeshRevision(root);
      auto &d=cache.GetRenderDemandStore();
      d.NoteDemand(root,revision,chunk->GetLightFieldRevision(),0,1.0,epoch,chunk->GetIncarnation());
      d.NoteLightCalculationSettled(root,epoch,chunk->GetIncarnation(),
          chunk->GetLightFieldRevision(),chunk->GetBlockIdRevision());
      return ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache,world,root);
    };
    cache.MarkDirtyPriority(root);
    ChunkMeshCaptureAdmissionTestAccess::QueuePacked(cache,capture(),registry);
    if(phase>0) {
      ChunkMeshCaptureAdmissionTestAccess::KickOnly(cache,registry); glFinish();
      if(phase==2) Expect(ChunkMeshCaptureAdmissionTestAccess::AdvancePackedToKicked(cache,registry),
          "mixed owner fixture reaches actual Kicked phase");
    }
    const auto old_revision = cache.GetChunkMeshRevision(root);
    world.SetBlock({12,8,8},kStone);
    if (!settings_switch)
      cache.InvalidateInFlightMeshBuild(root);
    auto newer=capture();
    Expect(!settings_switch || newer.sourceRevision == old_revision,
           "settings control covers a distinct newer job sharing the revision");
    Expect(cache.GetCaptureStore().TryCommit(root,newer.sourceRevision,
        newer.sourceWorldEpoch,newer,nullptr),"mixed owner retains current capture");
    Expect(ChunkMeshCaptureAdmissionTestAccess::AdmitCpuThenAdvanceReceiptFrame(
        cache,newer,registry) && mesher.WaitEntered(),"actual newer CPU owner is held at barrier");
    if (settings_switch)
    {
      observation::Counts requests;
      {
        const observation::Scope allocation(0);
        settings.GpuPackedMeshing = false;
        cache.SetRenderSettings(settings);
        cache.DrainPendingGpuMeshes(world, registry, 0, -1.0);
        requests = observation::Snapshot();
      }
      Expect(requests.attempts == 0 && ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 2,
             "newer CPU owner lets the obsolete packed result retire without admitting duplicate work");
    }
    else
      ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache,world,registry);
    const bool preserved=cache.HasCpuMeshBuildInFlight(root) &&
        cache.GetInflightSourceRevision(root)==newer.sourceRevision &&
        cache.GetCaptureStore().TryGet(world,root,newer.sourceRevision).has_value() &&
        !cache.IsChunkMeshDirty(root) && !cache.IsRemeshAfterApplyPending(root) &&
        cache.GetPendingGpuAppliesCount()==0;
    if(edit) {world.SetBlock({8,8,12},kStone); cache.MarkDirty(root);}
    const bool genuine=!edit || cache.IsRemeshAfterApplyPending(root);
    mesher.Release();
    Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
           "new CPU worker releases explicit barrier");
    cache.DrainAsyncMeshResults(world,registry,8);
    if(edit) {
      auto latest=capture();
      Expect(cache.GetCaptureStore().TryCommit(root,latest.sourceRevision,
          latest.sourceWorldEpoch,latest,nullptr),"real follow-up recaptures input");
      const auto tick=cache.RebuildDirtyChunksWithStats(world,registry,0,8,false,0);
      Expect(tick.Scheduled==1 && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
          "genuine follow-up actual CPU worker completes");
      cache.DrainAsyncMeshResults(world,registry,8);
    }
    const bool current=cache.IsPublishedMeshCurrentForInputs(root,world) &&
        !cache.HasPendingDirty() && !cache.IsRemeshAfterApplyPending(root) &&
        mesher.builds==(edit?2u:1u);
    std::cout<<"old_gpu_new_cpu phase="<<phase<<" edit="<<edit<<" preserved="<<preserved
             <<" genuine="<<genuine<<" current="<<current;
    if (settings_switch)
      std::cout << " settings_switch=1";
    std::cout << '\n';
    Expect(preserved && genuine && current,"old GPU retirement preserves newer CPU and genuine follow-up");
  }
}
#endif

#if defined(SECTION_LIGHT_BINDING_DRIVER)
void TestGpuStagingSlotOwnership()
{
  using namespace cutum;
  UGpuMeshSlotAllocator allocator;
  Expect(allocator.Init(2),
         "staging ownership fixture initializes actual GL storage");
  const auto first =
      allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
  Expect(first.IsValid() && allocator.OwnsStagingSlot(first),
         "allocated staging slot receives an exact ownership key");
  Expect(allocator.ReleaseStagingSlot(first),
         "staging key releases its own allocation");
  allocator.FreeSlotByIndex(first.Index());
  Expect(allocator.GetFreeSlotCount() == 2 &&
             !allocator.ReleaseStagingSlot(first),
         "repeated staging release cannot duplicate free-list entries");
  const auto second =
      allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
  Expect(second.Index() == first.Index() &&
             second.Generation() != first.Generation() &&
             !allocator.ReleaseStagingSlot(first) &&
             allocator.OwnsStagingSlot(second),
         "old staging generation cannot free a reused numeric index");
  allocator.BindCommittedSlot({0, 0, 0}, second.Index());
  Expect(!allocator.ReleaseStagingSlot(second) &&
             allocator.HasSlot({0, 0, 0}) &&
             !allocator.CaptureStagingSlotKey(second.Index()).IsValid(),
         "staging cleanup cannot retire a committed live image");
  allocator.Shutdown();
  Expect(!allocator.ReleaseStagingSlot(second) &&
             allocator.GetSlotByIndex(0) == nullptr,
         "shutdown invalidates keys without indexing released storage");
  UGpuMeshSlotAllocator replacement;
  Expect(replacement.Init(2),
         "replacement allocator initializes actual GL storage");
  const auto fresh =
      replacement.CaptureStagingSlotKey(replacement.AllocateStagingSlot(false));
  Expect(fresh.Index() == first.Index() &&
             fresh.Generation() == first.Generation() &&
             !replacement.ReleaseStagingSlot(first) &&
             replacement.OwnsStagingSlot(fresh),
         "allocator replacement cannot alias a retained index and generation");
  replacement.Shutdown();
}

void TestGpuReadbackOwnership()
{
  using namespace cutum;
  UGpuMeshPipeline pipeline;
  Expect(pipeline.Init(2),
         "readback fixture initializes actual pipeline storage");
  auto first = GpuMeshPipelineReadbackTestAccess::Acquire(pipeline);
  auto stale = first;
  auto old_storage = first;
  Expect(pipeline.OwnsReadbackSlot(first),
         "actual readback reservation owns its key");
  pipeline.ReleaseReadbackSlot(first);
  auto current = GpuMeshPipelineReadbackTestAccess::Acquire(pipeline);
  Expect(current.pboIndex == stale.pboIndex &&
             current.readbackKey.Generation() != stale.readbackKey.Generation(),
         "readback numeric index reuse advances its own generation");
  pipeline.ReleaseReadbackSlot(stale);
  Expect(pipeline.OwnsReadbackSlot(current),
         "old readback release preserves reused PBO");
  Expect(
      pipeline.GetAllocator().Init(2) && pipeline.OwnsReadbackSlot(current),
      "geometry storage reset does not revoke an independent readback owner");
  pipeline.ReleaseReadbackSlot(current);
  GpuMeshPipelineReadbackTestAccess::ResetStorage(pipeline);
  auto fresh = GpuMeshPipelineReadbackTestAccess::Acquire(pipeline);
  Expect(fresh.pboIndex == old_storage.pboIndex &&
             fresh.readbackKey.Generation() ==
                 old_storage.readbackKey.Generation(),
         "actual readback replacement exercises equal numeric index and "
         "generation");
  pipeline.ReleaseReadbackSlot(old_storage);
  Expect(pipeline.OwnsReadbackSlot(fresh),
         "old readback storage cannot release replacement storage");
  pipeline.ReleaseReadbackSlot(fresh);
  std::array<UGpuMeshPipeline::GpuApplyTicket, UGpuMeshPipeline::kReadbackRing>
      tickets;
  for (auto &ticket : tickets)
  {
    ticket = GpuMeshPipelineReadbackTestAccess::Acquire(pipeline);
    Expect(pipeline.OwnsReadbackSlot(ticket),
           "all bounded PBO slots remain reservable");
  }
  Expect(!pipeline.HasFreeReadbackSlot(),
         "actual readback pool observes its hard capacity");
  for (auto &ticket : tickets)
    pipeline.ReleaseReadbackSlot(ticket);
  pipeline.Shutdown();
}

void TestGpuTicketStorageReplacement(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock({4, 4, 4}, kStone);
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  cache.SetRenderSettings(settings);
  cache.MarkDirtyPriority({0, 0, 0});
  const auto snapshot = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(
      cache, world, {0, 0, 0});
  ChunkMeshCaptureAdmissionTestAccess::QueuePacked(cache, snapshot, registry);
  auto &ticket = ChunkMeshCaptureAdmissionTestAccess::KickOnly(cache, registry);
  glFinish();
  auto old_ticket = ticket;
  auto *pipeline = cache.GetGpuMeshPipeline();
  auto &allocator = pipeline->GetAllocator();
  Expect(allocator.Init(2),
         "active compute ticket sees replacement geometry storage");
  const auto replacement =
      allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
  std::vector<uint8_t> sentinel(UGpuMeshSlotAllocator::kBytesPerSlot, 0x5a);
  auto observed = sentinel;
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocator.GetQuadSsbo());
  glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sentinel.size(),
                  sentinel.data());
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
  uint32_t ignored = 0;
  const auto status =
      ticket.awaitingCounters
          ? pipeline->TryCompleteCountersAndEmit(ticket, registry, 0)
          : pipeline->TryFinishComputePasses(ticket, registry, ignored, nullptr,
                                             nullptr, nullptr, 0);
  Expect(
      status == UGpuMeshPipeline::GpuFinishStatus::Failed,
      "obsolete ticket cannot poll or emit into replacement geometry storage");
  ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
  glFinish();
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocator.GetQuadSsbo());
  glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, observed.size(),
                     observed.data());
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
  Expect(sentinel == observed && allocator.OwnsStagingSlot(replacement) &&
             !cache.HasLiveGpuDraw({0, 0, 0}) &&
             !pipeline->OwnsReadbackSlot(old_ticket),
         "stale compute cleanup preserves replacement bytes and releases its "
         "original PBO");
  std::array<UGpuMeshPipeline::GpuApplyTicket, UGpuMeshPipeline::kReadbackRing>
      tickets;
  for (auto &fresh : tickets)
  {
    fresh = GpuMeshPipelineReadbackTestAccess::Acquire(*pipeline);
    Expect(pipeline->OwnsReadbackSlot(fresh),
           "stale compute cleanup leaves every PBO reusable");
  }
  pipeline->ReleaseReadbackSlot(old_ticket);
  Expect(pipeline->OwnsReadbackSlot(tickets[0]),
         "repeated stale cleanup cannot release fresh readback");
  for (auto &fresh : tickets)
    pipeline->ReleaseReadbackSlot(fresh);
  allocator.ReleaseStagingSlot(replacement);
}

void TestGpuCapturePolicyTransitions(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  {
    UChunkMeshCache cache;
    cache.SetDeferMeshUntilLitFn([](glm::ivec3) { return true; });
    cache.GetCaptureStore().SetLightInputsPolicy(MeshLightInputs::Baked);
    Expect(cache.ShouldDeferMeshRepairUntilLit({0, 0, 0}),
           "baked repair retains the legacy lighting admission gate");
    cache.GetCaptureStore().SetLightInputsPolicy(MeshLightInputs::PhysicalField);
    Expect(cache.IsDeferMeshUntilLit({0, 0, 0}) &&
               !cache.ShouldDeferMeshRepairUntilLit({0, 0, 0}),
           "physical geometry repair uses publication policy despite raw "
           "column lighting deferral");
  }
  for (const bool kicked : {false, true})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock({4, 4, 4}, kStone);
    const glm::ivec3 root(0);
    DeferredTestMesher backend;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.GpuPackedMeshing = true;
    settings.Lighting = LightingMode::Flat;
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&backend);
    cache.SetMeshRebuildFocus(root, 4, 1);
    cache.MarkDirtyPriority(root);
    const auto snapshot =
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
    ChunkMeshCaptureAdmissionTestAccess::QueuePacked(cache, snapshot, registry);
    if (kicked)
    {
      ChunkMeshCaptureAdmissionTestAccess::KickOnly(cache, registry);
      glFinish();
    }
    auto &store = cache.GetCaptureStore();
    store.SetLightInputsPolicy(MeshLightInputs::PhysicalField);
    store.SetLightInputsPolicy(MeshLightInputs::Baked);
    const auto revision = cache.GetChunkMeshRevision(root);
    Expect(bool(store.CaptureAndStore(world, root, revision)),
           "GPU policy fixture captures actual replacement owner");
    ChunkMeshCaptureAdmissionTestAccess::TrackSource(cache, root, revision);
    ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
    Expect(
        cache.GetPendingGpuAppliesCount() == 0 &&
            cache.GetPublishCount(root) == 0 && !cache.HasLiveGpuDraw(root) &&
            ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 2 &&
            ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, root,
                                                              revision) &&
            store.TryGet(world, root, revision),
        "queued or computed GPU policy predecessor releases only its own "
        "resources");
    UFlatLightingPipeline flat;
    flat.FillAllLoadedChunks(world);
    const auto *chunk = world.GetChunkManager().GetChunk(root);
    const auto epoch = store.WorldEpoch();
    cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
        0, 1.0, epoch, chunk->GetIncarnation());
    cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
        chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, root,
        revision).has_value(), "policy successor captures actual current input");
    const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0);
    Expect(tick.Scheduled == 1 && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "policy successor real cache worker finishes without fresh MarkDirty");
    cache.DrainAsyncMeshResults(world, registry, 8);
    for (int n = 0; n < 8 && cache.GetPendingGpuAppliesCount(); ++n)
    {
      cache.DrainPendingGpuMeshes(world, registry, 8, 1000);
      glFinish();
    }
    const bool current = cache.IsPublishedMeshCurrentForInputs(root, world) &&
        cache.GetGpuMeshPipeline()->HasGpuMesh(root) && cache.GetPublishCount(root) == 1 &&
        !cache.IsChunkMeshDirty(root) && !cache.IsRemeshAfterApplyPending(root) &&
        cache.GetPendingGpuAppliesCount() == 0;
    Expect(current, "policy predecessor rejection preserves demanded actual GPU successor");
    std::cout << "gpu_policy_successor kicked=" << kicked << " current=" << current << '\n';
    Expect(glGetError() == GL_NO_ERROR,
           "GPU policy transition has no GL errors");
  }
}
#endif

#if defined(SECTION_LIGHT_BINDING_DRIVER)
size_t TestPackedPublicationRejection(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    PackedRejectionPath path, size_t prefix, bool original, bool evict)
{
  using namespace cutum;
  using Access = ChunkMeshCaptureAdmissionTestAccess;
  const bool expired_lit = path == PackedRejectionPath::ExpiredLit;
  const bool live_lit = path == PackedRejectionPath::LiveLit;
  const bool queued_repair = path == PackedRejectionPath::StaleDarkWithDirty;
  const bool stale_dark = path == PackedRejectionPath::StaleDark || queued_repair;
  const bool lit_predecessor = stale_dark || expired_lit || live_lit;
  const glm::ivec3 coord(-2, 0, 1);
  auto &admission = UPipelineAdmission::Get();
  const auto initial_gpu = admission.GpuPendingBytes();
  const auto initial_result = admission.ResultPendingBytes();
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  const glm::ivec3 base = coord * CHUNK_SIZE;
  world.SetBlock(base + glm::ivec3(4), kStone);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  DeferredTestMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = lit_predecessor ? LightingMode::Full : LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  cache.SetMeshRebuildFocus(coord, 4, 1);
  Access::InitPacked(cache);
  auto &allocator = cache.GetGpuMeshPipeline()->GetAllocator();
  const auto free_slots = allocator.GetFreeSlotCount();
  auto &demand = cache.GetRenderDemandStore();
  auto *chunk = world.GetChunkManager().GetChunk(coord);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  const auto incarnation = chunk->GetIncarnation();
  const auto schedule = [&]
  {
    const auto revision = cache.GetChunkMeshRevision(coord);
    demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 1.0,
                      epoch, incarnation);
    demand.NoteLightCalculationSettled(coord, epoch, incarnation,
                                       chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    Expect(Access::CaptureForSchedule(cache, world, coord, revision) &&
               cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0).Scheduled == 1 &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "packed rejection starts with an actual CPU handoff");
    cache.DrainAsyncMeshResults(world, registry, 8);
    Expect(cache.GetPendingGpuAppliesCount() == 1 &&
               admission.GpuPendingBytes() > initial_gpu && admission.ResultPendingBytes() > initial_result,
           "the packed candidate owns both byte reservations");
    const auto &ticket = Access::KickOnly(cache, registry);
    if (ticket.awaitingCounters)
      Expect(Access::AdvancePackedToKicked(cache, registry),
             "actual packed geometry reaches the staged slot");
    glFinish();
    return ticket.slotKey;
  };
  cache.MarkDirtyPriority(coord);
  if (lit_predecessor)
  {
    schedule();
    Access::DrainPacked(cache, world, registry);
    Expect(cache.GetPublishCount(coord) == 1 && cache.ChunkHasLitDrawableFace(coord) &&
               cache.HasLiveGpuDraw(coord),
           "dark rejection starts with an actual lit packed predecessor");
    world.SetBlock(base + glm::ivec3(6, 4, 4), kStone);
    chunk->ReplaceLightData({});
    cache.MarkDirty(coord);
  }
  const auto predecessor = cache.GetPublishCount(coord);
  const auto prior_slot = cache.QueryLiveGpuResidencyToken(coord);
  const auto revision = cache.GetChunkMeshRevision(coord);
  const auto key = schedule();
  const auto held_gpu = admission.GpuPendingBytes();
  const auto held_result = admission.ResultPendingBytes();
  const auto read_quads = [&]
  {
    std::array<uint64_t, 6> quads{};
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocator.GetQuadSsbo());
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,
                       static_cast<GLintptr>(key.Index()) * allocator.kBytesPerSlot,
                       sizeof(quads), quads.data());
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    return quads;
  };
  const auto quads = read_quads();
  Expect(allocator.OwnsStagingSlot(key) &&
             std::any_of(quads.begin(), quads.end(), [](uint64_t q) { return q != 0; }),
         "publication candidate has a live, nonempty driver slot");
  if (stale_dark)
    world.SetBlock(base + glm::ivec3(8, 4, 4), kStone);
  else
    demand.InvalidateLightCalculationSettlement(coord, epoch, incarnation);
  if (queued_repair)
    Access::SeedPublishedLightRepair(cache, coord);
  int debt_attempts = 0;
  int debt_delivered = 0;
  if (expired_lit)
    Access::ExpireLitHold(cache, coord);
  if (expired_lit || live_lit)
  {
    cache.SetOnFaceDebtFn([&](glm::ivec3 target)
    {
      Expect(target == coord, "expiry sends face debt for the rejected section");
      ++debt_attempts;
      ::operator delete(::operator new(67));
      ++debt_delivered;
    });
  }
  std::optional<observation::Scope> allocation;
  int visits = 0;
  cache.SetDeferMeshUntilLitFn([&](glm::ivec3 target)
  {
    if (Access::IsApplyingPackedDelivery(cache))
    {
      Expect(target == coord, "allocation starts in the packed publication gate");
      Expect(!lit_predecessor || Access::ApplyingDarkPackedDelivery(cache, stale_dark),
             "the driver emitted the required current or stale dark candidate");
      if (++visits == 1)
        allocation.emplace(prefix);
    }
    return false;
  });
  bool threw = false;
  try
  {
    Access::DrainPacked(cache, world, registry);
  }
  catch (const std::bad_alloc &)
  {
    threw = true;
  }
  const auto counts = observation::Snapshot();
  allocation.reset();
  cache.SetDeferMeshUntilLitFn({});
  Expect(visits == 1 && cache.GetPublishCount(coord) == predecessor &&
             cache.QueryLiveGpuResidencyToken(coord) == prior_slot,
         "the rejected result preserves the previous publication");
  if (original)
  {
    Expect(threw && counts.refusals && !allocator.OwnsStagingSlot(key) &&
               !cache.IsChunkMeshDirty(coord) &&
               (lit_predecessor || !Access::TracksSource(cache, coord, revision)),
           "original apply retires the slot before acquiring Dirty");
    if (expired_lit)
    {
      Expect(Access::PriorLitAttempts(cache, coord) == 0 && debt_attempts == 1 && debt_delivered == 0,
             "original expiry clears the age and loses face debt when its callback refuses");
      std::cout << "packed_expired_lit_original threw=1 staging=0 dirty=0 age=0 face_debt=0\n";
    }
    else if (live_lit)
    {
      Expect(Access::PriorLitAttempts(cache, coord) == 0 && debt_attempts == 0,
             "original live-lit rejection loses the current hold bookkeeping");
      std::cout << "packed_live_lit_original threw=1 staging=0 dirty=0 age=0 prior_lit=1\n";
    }
    else if (stale_dark)
      std::cout << "packed_stale_dark_original threw=1 staging=0 dirty=0 prior_lit=1\n";
    else
      std::cout << "packed_first_reject_original threw=1 staging=0 active=0 dirty=0\n";
    return counts.attempts;
  }
  const bool refused = prefix != SIZE_MAX;
  Expect(!threw && (counts.refusals != 0) == refused, "controlled rejection attempts are recoverable");
  if (stale_dark || live_lit)
    Expect(cache.GetPriorLitHoldAgeMax() == (refused ? 0 : 1),
           "a refused admission leaves lit hold age unchanged");
  if (live_lit)
    Expect(debt_attempts == 0, "live retention does not emit the expiry notification");
  if (expired_lit)
    Expect(Access::PriorLitAttempts(cache, coord) == (refused ? 1 : 0) &&
               Access::PriorLitAgeMs(cache, coord) == (refused ? kPriorLitConvergeDeadlineMs : 0) &&
               debt_attempts == 1 && debt_delivered == (prefix != 0),
           "expiry retains its age and remembers a successful face-debt delivery");
  if (refused)
    Expect(Access::HasHeldPackedDelivery(cache) && Access::TracksSource(cache, coord, revision) &&
               allocator.OwnsStagingSlot(key) && read_quads() == quads &&
               admission.GpuPendingBytes() == held_gpu && admission.ResultPendingBytes() == held_result,
           "refused retry keeps the exact staging owner and both credits");
  if (evict)
  {
    size_t repeats = 0;
    {
      const observation::Scope refuse_again(0);
      Access::DrainPacked(cache, world, registry);
      repeats = observation::Snapshot().refusals;
    }
    Expect(repeats == 1 && Access::HasHeldPackedDelivery(cache) &&
               Access::TracksSource(cache, coord, revision) && allocator.OwnsStagingSlot(key) &&
               read_quads() == quads && admission.GpuPendingBytes() == held_gpu &&
               admission.ResultPendingBytes() == held_result &&
               (!(stale_dark || live_lit) || cache.GetPriorLitHoldAgeMax() == 0),
           "another driver drain preserves the same candidate during persistent refusal");
    if (expired_lit)
      Expect(Access::PriorLitAttempts(cache, coord) == 1 &&
                 Access::PriorLitAgeMs(cache, coord) == kPriorLitConvergeDeadlineMs &&
                 debt_delivered == (prefix != 0) && debt_attempts == (prefix == 0 ? 2 : 1),
             "a second refusal preserves expiry and its face-debt progress");
    std::cout << (live_lit ? "packed_live_lit_repeat"
                            : expired_lit ? "packed_expired_lit_repeat"
                              : stale_dark ? "packed_stale_dark_repeat" : "packed_first_reject_repeat")
              << " refusals=" << repeats << '\n';
    cache.RemoveChunk(coord);
    world.GetChunkManager().RemoveChunk(coord);
  }
  Access::DrainPacked(cache, world, registry);
  Expect(cache.IsChunkMeshDirty(coord) == (!evict && !live_lit) &&
             !Access::HasHeldPackedDelivery(cache) && !Access::TracksSource(cache, coord, revision) &&
             !allocator.OwnsStagingSlot(key) &&
             allocator.GetFreeSlotCount() == free_slots - (lit_predecessor && !evict ? 1u : 0u) &&
             admission.GpuPendingBytes() == initial_gpu && admission.ResultPendingBytes() == initial_result,
         "retry or eviction retires the slot and credits exactly once");
  if (!evict)
  {
    Expect(lit_predecessor && !queued_repair && !live_lit ? cache.GetChunkMeshRevision(coord) > revision
                                                        : cache.GetChunkMeshRevision(coord) == revision,
           "the requeued work uses the revision required by the rejection policy");
    Expect(cache.IsRemeshAfterApplyPending(coord) == queued_repair,
           "the existing Dirty owner retains exactly one follow-up");
    if (lit_predecessor)
    {
      Expect(cache.QueryLiveGpuResidencyToken(coord) == prior_slot &&
                 (!stale_dark || cache.GetPriorLitHoldAgeMax() == 1),
             "the lit predecessor survives rejection and repair admission");
      if (expired_lit)
        Expect(Access::PriorLitAttempts(cache, coord) == 0 && debt_delivered == 1 &&
                   debt_attempts == (prefix == 0 ? 2 : 1),
               "normal drain delivers face debt once and settles the expired hold");
      if (live_lit)
      {
        Expect(Access::PriorLitAttempts(cache, coord) == 1 &&
                   !ShouldExpirePriorLitHold(Access::PriorLitAgeMs(cache, coord)) && debt_attempts == 0,
               "normal drain counts the still-live hold once");
        cache.SetDeferMeshUntilLitFn([](glm::ivec3) { return true; });
        for (int tick = 0; tick != 3; ++tick)
          Expect(cache.RebuildDirtyChunksWithStats(world, registry, 8, 8, false, 0).Scheduled == 0 &&
                     cache.QueryLiveGpuResidencyToken(coord) == prior_slot,
                 "the light gate retains the image without scheduling repeat work");
        cache.SetDeferMeshUntilLitFn({});
      }
      flat.FillChunkInitialLight(*chunk);
      if (live_lit)
        cache.MarkDirty(coord, MeshRevisionBumpReason::PriorityRelitInstallRepair);
    }
    schedule();
    Access::DrainPacked(cache, world, registry);
    Expect(cache.GetPublishCount(coord) == predecessor + 1 && cache.IsPublishedMeshCurrentForInputs(coord, world) &&
               cache.ChunkHasLitDrawableFace(coord) && cache.GetGpuMeshPipeline()->HasGpuMesh(coord) && !cache.HasPendingDirty() &&
               admission.GpuPendingBytes() == initial_gpu && admission.ResultPendingBytes() == initial_result,
           "normal scheduling publishes one certified packed successor");
  }
  if (prefix == SIZE_MAX)
    std::cout << (live_lit ? "packed_live_lit"
                            : expired_lit ? "packed_expired_lit"
                              : queued_repair ? "packed_stale_dark_with_dirty"
                                : stale_dark ? "packed_stale_dark" : "packed_first_reject")
              << " prefixes=" << counts.attempts << " peak=" << counts.peak << '\n';
  return counts.attempts;
}

void TestPackedDeliveryAllocationRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, bool await_field,
    MeshPublicationProbe publication,
    bool boundary)
{
  using namespace cutum;
  const glm::ivec3 coord(-2, 0, 1);
  for (int mode = 0; mode != (await_field ? 2 : 3); ++mode)
  {
    const bool evict = mode == 1;
    const bool stale = mode == 2;
    auto &admission = UPipelineAdmission::Get();
    const auto initial_gpu = admission.GpuPendingBytes();
    const auto initial_result = admission.ResultPendingBytes();
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    DeferredTestMesher backend;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.GpuPackedMeshing = true;
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&backend);
    cache.SetMeshRebuildFocus(coord, 4, 1);
    ChunkMeshCaptureAdmissionTestAccess::InitPacked(cache);
    bool refuse = true;
    int binding_visits = 0;
    std::optional<observation::Scope> ready_field_refusal;
    cache.SetPrepareRenderLightFn(
        [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
            const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          ++binding_visits;
          if (refuse)
          {
            if (await_field)
            {
              if (!ready_field_refusal)
                ready_field_refusal.emplace(0);
              return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
            }
            const std::lock_guard lock(observation::StateMutex);
            observation::State.fail_after = observation::State.attempts;
            return {};
          }
          return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
        });
    cache.MarkDirtyPriority(coord);
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto *chunk = world.GetChunkManager().GetChunk(coord);
    const auto revision = cache.GetChunkMeshRevision(coord);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    auto &demand = cache.GetRenderDemandStore();
    const auto settle_light = [&]
    {
      const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
      Expect(field.inputs_complete && field.chunks.size() == 1,
             "packed delivery computes the actual field");
      world.GetChunkManager().ReplaceComputedSectionLightVolume(
          coord, *field.chunks[0].padded_light, true, true);
      Expect(world.RecordLightCalculation(field, registry.GetDefinitionsCatalogSnapshot()) == 1,
             "packed delivery installs the current field certificate");
      demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 1, epoch, chunk->GetIncarnation());
      demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                         chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    };
    if (!await_field)
      settle_light();
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, revision).has_value() &&
               cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0).Scheduled == 1 &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "packed delivery starts with an actual accepted worker job");
    cache.DrainAsyncMeshResults(world, registry, 8);
    const auto held_gpu = admission.GpuPendingBytes();
    const auto held_result = admission.ResultPendingBytes();
    Expect(cache.GetPendingGpuAppliesCount() == 1 && held_gpu > initial_gpu && held_result > initial_result,
           "packed delivery starts with both real admission credits");
    const auto &ticket = ChunkMeshCaptureAdmissionTestAccess::KickOnly(cache, registry);
    if (ticket.awaitingCounters)
      Expect(ChunkMeshCaptureAdmissionTestAccess::AdvancePackedToKicked(cache, registry),
             "packed delivery emits actual staged quads");
    glFinish();
    const auto key = ticket.slotKey;
    auto &allocator = cache.GetGpuMeshPipeline()->GetAllocator();
    const auto read_slot = [&]()
    {
      std::array<uint64_t, 6> values{};
      glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocator.GetQuadSsbo());
      glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,
                         static_cast<GLintptr>(key.Index() * allocator.kBytesPerSlot),
                         sizeof(values), values.data());
      glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
      return values;
    };
    const auto original_quads = read_slot();
    if (publication != MeshPublicationProbe::None)
    {
      refuse = false;
      bool refuse_lit = true;
      int coverage = 0;
      int lit = 0;
      int boundary_delivered = 0;
      size_t refusals = 0;
      if (boundary)
        cache.SetOnBoundaryOverlayPublishedFn([&](glm::ivec3 target, uint8_t mask)
        {
          Expect(target == coord && mask == 0 && cache.GetPublishCount(coord) == 1 &&
                     allocator.GetSlot(coord) && allocator.GetSlot(coord)->generation == key.Generation(),
                 "packed boundary uses the committed slot and its mask");
          if (refuse_lit)
            RefuseMeshNoticeAllocation(refusals);
          ++boundary_delivered;
        });
      cache.SetOnFirstDrawableCoverageFn([&](glm::ivec3 target)
      {
        Expect(target == coord && cache.GetPublishCount(coord) == 1 &&
                   allocator.GetSlot(coord) && allocator.GetSlot(coord)->generation == key.Generation(),
               "packed coverage uses the committed slot");
        Expect(!boundary || boundary_delivered == 1, "packed coverage follows its boundary");
        ++coverage;
      });
      cache.SetOnLitDrawableCommittedFn([&](glm::ivec3 target)
      {
        Expect(target == coord && coverage == 1 && cache.GetPublishCount(coord) == 1,
               "packed lit notification follows the successful coverage");
        if (!boundary && refuse_lit)
          RefuseMeshNoticeAllocation(refusals);
        ++lit;
      });
      for (int tick = 0; tick < 4; ++tick)
        cache.DrainPendingGpuMeshes(world, registry, 8, -1.0);
      const auto held = cache.InspectPublicationStorage({});
      Expect(refusals == 4 && coverage == (boundary ? 0 : 1) && lit == 0 &&
                 boundary_delivered == 0 && read_slot() == original_quads &&
                 held.pending_publication_notices == 1 && held.embedded_notice_bytes > 0 &&
                 cache.GetPublishCount(coord) == 1 && cache.GetPendingGpuAppliesCount() == 0 &&
                 cache.HasPendingAsyncMeshWork() && !cache.HasInflightMeshBuild(coord) &&
                 admission.GpuPendingBytes() == initial_gpu && admission.ResultPendingBytes() == initial_result,
             "a refused packed lit notification retains the committed slot without its staging credits");
      const bool evict_notice = publication == MeshPublicationProbe::Eviction;
      if (evict_notice)
        cache.RemoveChunk(coord);
      refuse_lit = false;
      for (int tick = 0; tick < 3; ++tick)
        cache.DrainPendingGpuMeshes(world, registry, 8, -1.0);
      const auto *slot = allocator.GetSlot(coord);
      Expect(!cache.HasPendingAsyncMeshWork() && coverage == (boundary && evict_notice ? 0 : 1) &&
                 (!boundary || boundary_delivered == coverage) && lit == (evict_notice ? 0 : 1) &&
                 cache.GetPublishCount(coord) == (evict_notice ? 0u : 1u) &&
                 (evict_notice ? !slot : slot && slot->generation == key.Generation()),
             "packed lit delivery completes once or retires with the evicted slot");
      std::cout << (boundary ? "mesh_packed_boundary" : "mesh_packed_publication")
                << " evict=" << evict_notice << " refusals=" << refusals
                << " coverage=" << coverage << " lit=" << lit
                << " resident_notice_bytes=" << held.embedded_notice_bytes << '\n';
      return;
    }
    if (await_field)
    {
      cache.DrainPendingGpuMeshes(world, registry, 8, -1.0);
      Expect(cache.GetPendingGpuAppliesCount() == 0 && allocator.OwnsStagingSlot(key) &&
                 cache.IsGeometryAwaitingLight(coord) &&
                 admission.GpuPendingBytes() == initial_gpu && admission.ResultPendingBytes() == held_result,
             "ready-field control starts with a parked packed slot and its result credit");
      settle_light();
    }
    const auto waiting_charge = cache.GetGeometryAwaitingLightBytes();
    bool threw = false;
    size_t refusals = 0;
    {
      std::optional<observation::Scope> allocation;
      if (!await_field)
        allocation.emplace();
      try
      {
        for (int attempt = 0; attempt < 4; ++attempt)
          if (await_field)
            ChunkMeshCaptureAdmissionTestAccess::DrainAwaitingLight(cache, world, registry);
          else
            cache.DrainPendingGpuMeshes(world, registry, 8, -1.0);
      }
      catch (const std::bad_alloc &)
      {
        threw = true;
      }
      if (allocation || ready_field_refusal)
        refusals = observation::Snapshot().refusals;
    }
    ready_field_refusal.reset();
    Expect(!threw, "packed GPU delivery must retain its result through persistent allocation refusal");
    Expect(binding_visits > 0 && refusals >= 4 &&
               cache.GetPendingGpuAppliesCount() == (await_field ? 0 : 1) &&
               cache.GetGeometryAwaitingLightCount() == (await_field ? 1 : 0) &&
               cache.GetGeometryAwaitingLightBytes() == waiting_charge && cache.HasInflightMeshBuild(coord) &&
               cache.GetPublishCount(coord) == 0 && allocator.OwnsStagingSlot(key) &&
               admission.GpuPendingBytes() == (await_field ? initial_gpu : held_gpu) &&
               admission.ResultPendingBytes() == held_result &&
               read_slot() == original_quads,
           "packed GPU refusal preserves the emitted slot, request and both credits");
    if (evict)
    {
      cache.RemoveChunk(coord);
      Expect(cache.GetPendingGpuAppliesCount() == 0 && !allocator.OwnsStagingSlot(key),
             "eviction releases the exact held packed slot immediately");
    }
    if (stale)
      cache.GetCaptureStore().BumpWorldEpoch();
    refuse = false;
    cache.DrainPendingGpuMeshes(world, registry, 8, -1.0);
    const auto *slot = allocator.GetSlot(coord);
    const bool publish = !evict && !stale;
    Expect(cache.GetPendingGpuAppliesCount() == 0 && !cache.HasInflightMeshBuild(coord) &&
               cache.GetGeometryAwaitingLightCount() == 0 && cache.GetGeometryAwaitingLightBytes() == 0 &&
               admission.GpuPendingBytes() == initial_gpu && admission.ResultPendingBytes() == initial_result &&
               cache.GetPublishCount(coord) == (publish ? 1u : 0u) &&
               (publish ? slot && slot->generation == key.Generation() && read_slot() == original_quads : !slot) &&
               (!stale || cache.IsChunkMeshDirty(coord)),
           "packed GPU recovery adopts the original slot or retires the stale or evicted delivery");
    if (await_field)
      std::cout << "ready_field_packed_refusal evict=" << evict << " refusals=" << refusals
                << " charge=" << waiting_charge << '\n';
    else
      std::cout << "packed_delivery_refusal evict=" << evict << " stale=" << stale
                << " refusals=" << refusals << '\n';
  }
}
#endif

#if defined(SECTION_LIGHT_BINDING_DRIVER)
size_t TestPackedSettingsHandoff(cutum::UBlockRegistry &registry,
                                       const cutum::UBlockDefinitionStorage *definitions,
                                       PackedSettingsPhase phase, size_t cutoff,
                                       bool baseline, bool evict)
{
  using namespace cutum;
  const glm::ivec3 coord(-2, 0, 1);
  const bool awaiting = phase == PackedSettingsPhase::AwaitingLight;
  const bool inside_callback = phase == PackedSettingsPhase::Applying;
  auto &admission = UPipelineAdmission::Get();
  const auto initial_gpu = admission.GpuPendingBytes();
  const auto initial_result = admission.ResultPendingBytes();
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
  DeferredTestMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  cache.SetMeshRebuildFocus(coord, 4, 1);
  ChunkMeshCaptureAdmissionTestAccess::InitPacked(cache);
  std::optional<observation::Scope> hold_refusal;
  bool prepare_held = phase == PackedSettingsPhase::Held;
  bool switch_in_callback = inside_callback;
  const auto switch_mode = [&]()
  {
    settings.GpuPackedMeshing = false;
    cache.SetRenderSettings(settings);
  };
  cache.SetPrepareRenderLightFn(
      [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
          const SectionRenderLightSnapshot &light) -> std::shared_ptr<SectionRenderLightBinding>
      {
        if (std::exchange(prepare_held, false))
        {
          hold_refusal.emplace(0);
          return {};
        }
        auto binding = std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
        if (std::exchange(switch_in_callback, false))
          switch_mode();
        return binding;
      });
  cache.MarkDirtyPriority(coord);
  const auto revision = cache.GetChunkMeshRevision(coord);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  const auto *chunk = world.GetChunkManager().GetChunk(coord);
  auto &demand = cache.GetRenderDemandStore();
  const auto settle_light = [&]()
  {
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
    Expect(field.inputs_complete && field.chunks.size() == 1, "packed settings fixture computes the field");
    world.GetChunkManager().ReplaceComputedSectionLightVolume(coord, *field.chunks[0].padded_light, true, true);
    Expect(world.RecordLightCalculation(field, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "packed settings fixture installs a current field");
    demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 1, epoch, chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                       chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  };
  if (!awaiting)
    settle_light();
  else
    demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 1, epoch, chunk->GetIncarnation());
  const auto schedule = [&]()
  {
    return ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
               cache, world, coord, cache.GetChunkMeshRevision(coord)).has_value() &&
           cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0).Scheduled == 1 &&
           cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5));
  };
  Expect(schedule(), "packed settings fixture starts from a real worker job");
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(cache.GetPendingGpuAppliesCount() == 1 && !cache.IsChunkMeshDirty(coord) &&
             admission.GpuPendingBytes() > initial_gpu && admission.ResultPendingBytes() > initial_result,
         "packed settings fixture owns the queued GPU job and both credits");
  auto &allocator = cache.GetGpuMeshPipeline()->GetAllocator();
  GpuStagingSlotKey key;
  if (phase != PackedSettingsPhase::Queued)
  {
    const auto &ticket = ChunkMeshCaptureAdmissionTestAccess::KickOnly(cache, registry);
    Expect(ticket.awaitingCounters, "packed settings fixture observes dispatched counter state");
    if (phase != PackedSettingsPhase::Dispatched)
      Expect(ChunkMeshCaptureAdmissionTestAccess::AdvancePackedToKicked(cache, registry),
             "packed settings fixture observes emitted and fenced state");
    glFinish();
    key = ticket.slotKey;
    if (phase == PackedSettingsPhase::Held || awaiting || inside_callback)
    {
      cache.DrainPendingGpuMeshes(world, registry, 1, -1.0);
      if (hold_refusal)
      {
        const auto held = observation::Snapshot();
        hold_refusal.reset();
        Expect(held.refusals > 0 && held.live == 0, "hold fixture refuses only the successor publication");
      }
      Expect(awaiting ? cache.IsGeometryAwaitingLight(coord)
                      : ChunkMeshCaptureAdmissionTestAccess::HasHeldPackedDelivery(cache),
             "packed settings fixture retains a completed staging slot");
    }
  }
  const auto gpu_bytes = admission.GpuPendingBytes();
  const auto result_bytes = admission.ResultPendingBytes();
  const auto pending_count = cache.GetPendingGpuAppliesCount();
  const auto awaiting_bytes = cache.GetGeometryAwaitingLightBytes();
  const auto generation = cache.GetCaptureStore().CapturePolicyGeneration();
  observation::Counts counts;
  {
    const observation::Scope allocation(cutoff);
    if (!inside_callback)
      switch_mode();
    cache.DrainPendingGpuMeshes(world, registry, 0, -1.0);
    cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, -1.0);
    counts = observation::Snapshot();
  }
  if (baseline)
  {
    Expect(!cache.GetRenderSettings().GpuPackedMeshing &&
               cache.GetPendingGpuAppliesCount() == 1 && !cache.IsChunkMeshDirty(coord) &&
               admission.GpuPendingBytes() == gpu_bytes && admission.ResultPendingBytes() == result_bytes,
           "original code strands an accepted packed job and both credits after disabling packed mode");
    std::cout << "packed_settings_original stranded_queue=1 retained_credits=2\n";
    return counts.attempts;
  }
  Expect(!cache.GetRenderSettings().GpuPackedMeshing &&
             cache.GetCaptureStore().CapturePolicyGeneration() == generation &&
             cache.GetPublishCount(coord) == 0,
         "packed mode switches without changing capture policy or publishing the old candidate");
  if (cutoff != SIZE_MAX)
  {
    Expect(counts.refusals > 0 && cache.HasPendingDirty() && !cache.IsChunkMeshDirty(coord) &&
               cache.GetPendingGpuAppliesCount() == pending_count &&
               cache.GetGeometryAwaitingLightBytes() == awaiting_bytes &&
               admission.GpuPendingBytes() == gpu_bytes && admission.ResultPendingBytes() == result_bytes &&
               (phase == PackedSettingsPhase::Queued || allocator.OwnsStagingSlot(key)) &&
               ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, coord, revision),
           "refused packed settings transfer retains the exact slot, credits and source");
    if (evict)
      cache.RemoveChunk(coord);
    cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, -1.0);
  }
  Expect(cache.GetPendingGpuAppliesCount() == 0 && !cache.IsGeometryAwaitingLight(coord) &&
             !cache.IsGpuExtractInFlight(coord) && !cache.HasInflightMeshBuild(coord) &&
             allocator.GetFreeSlotCount() == 2 && admission.GpuPendingBytes() == initial_gpu &&
             admission.ResultPendingBytes() == initial_result && cache.GetDirtyCount() == (evict ? 0u : 1u),
         "ordinary drain releases packed resources only after establishing its replacement");
  if (!evict)
  {
    if (awaiting)
      settle_light();
    Expect(schedule(), "the original request schedules an ordinary replacement");
    cache.DrainAsyncMeshResults(world, registry, 8);
    Expect(cache.GetPublishCount(coord) == 1 && !cache.HasLiveGpuDraw(coord) &&
               cache.IsPublishedMeshCurrentForInputs(coord, world) && !cache.HasPendingDirty(),
           "the replacement publishes once through the CPU path");
  }
  Expect(glGetError() == GL_NO_ERROR, "packed settings transfer leaves no GL error");
  if (cutoff == SIZE_MAX)
    std::cout << "packed_settings_storage phase=" << static_cast<int>(phase)
              << " requested_peak=" << counts.peak << " live_after=" << counts.live << '\n';
  return counts.attempts;
}

void TestPackedGeometryWaitsForPhysicalLight(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const glm::ivec3 root(0);
  for (int lifecycle = 0; lifecycle < 14; ++lifecycle)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock({4, 4, 4}, kStone);
    if (lifecycle == 10)
      for (int x = -16; x < 32; ++x)
        for (int z = -16; z < 32; ++z)
          world.SetBlock({x, 31, z}, kStone);
    if (lifecycle == 9)
      world.SetBlock({68, 4, 4}, kStone);
    auto *chunk = world.GetChunkManager().GetChunk(root);
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    if (lifecycle == 10)
    {
      const auto unverified =
          UChunkRelightSnapshot::CaptureSections(world, spec, {root})
              .Compute(registry);
      Expect(unverified.inputs_complete && unverified.chunks.size() == 1,
             "zero-field packed fixture computes complete physical inputs");
      chunk->ReplaceComputedLightVolume(*unverified.chunks[0].padded_light,
                                        true, true);
    }
    const auto captured_light_revision = chunk->GetLightFieldRevision();
    SectionRenderLightBindings resources;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    cache.SetMeshRebuildFocus(root, 4, 1);
    const auto geometry = world.CaptureGeometryRenderInputs(
        root, registry.GetDefinitionsCatalogSnapshot());
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    Expect(resources.BeginWorld(epoch, geometry.world_geometry_identity,
                                lifecycle == 9 ? 1 : 4,
                                4u * SectionLightVolume::CellCount, 4),
           "packed waiting fixture initializes actual physical resources");
    bool reset_during_prepare = false;
    GpuStagingSlotKey replacement_key;
    cache.SetPrepareRenderLightFn(
        [&](uint64_t source_epoch, const SectionGeometryRenderInputs &source,
            const SectionRenderLightSnapshot &light)
        {
          auto binding = resources.Prepare(source_epoch, source, light);
          if (lifecycle >= 12)
          {
            cache.GetCaptureStore().SetLightInputsPolicy(
                MeshLightInputs::PhysicalField);
            cache.GetCaptureStore().SetLightInputsPolicy(
                MeshLightInputs::Baked);
          }
          if (reset_during_prepare)
          {
            auto &slots = cache.GetGpuMeshPipeline()->GetAllocator();
            Expect(slots.Init(2), "callback replaces actual packed storage");
            replacement_key =
                slots.CaptureStagingSlotKey(slots.AllocateStagingSlot(false));
          }
          return lifecycle == 13 ? nullptr : binding;
        });
    cache.MarkDirtyPriority(root);
    auto &demand = cache.GetRenderDemandStore();
    const auto revision = cache.GetChunkMeshRevision(root);
    demand.NoteDemand(root, revision, chunk->GetLightFieldRevision(), 0, 1.0,
                      epoch, chunk->GetIncarnation());
    const auto snapshot =
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
    Expect(!snapshot.renderLight && !snapshot.provisionalLightPreview &&
               snapshot.lightInputs == MeshLightInputs::PhysicalField,
           "packed source is light-free geometry before physical calculation "
           "proof");
    ChunkMeshCaptureAdmissionTestAccess::QueuePacked(cache, snapshot, registry);
    for (int tick = 0; tick < 8 && cache.GetPendingGpuAppliesCount(); ++tick)
    {
      ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
      glFinish();
    }
    if (cache.GetGeometryAwaitingLightCount() != 1)
      std::cerr << "packed waiting lifecycle=" << lifecycle << '\n';
    Expect(cache.GetLastGpuKickN() == 1 &&
               cache.GetGeometryAwaitingLightCount() == 1 &&
               cache.HasInflightMeshBuild(root) &&
               !cache.HasDrawableGreedyMesh(root) &&
               ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 1,
           "completed packed geometry retains staging ownership while awaiting "
           "light");
    auto &allocator = cache.GetGpuMeshPipeline()->GetAllocator();
    const auto generation = allocator.GetSlotByIndex(0)->generation;
    std::array<PackedQuad, 6> before{}, after{};
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocator.GetQuadSsbo());
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(before),
                       before.data());
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    switch (lifecycle)
    {
    case 1:
      cache.RemoveChunk(root);
      break;
    case 2:
      world.SetBlock({5, 4, 4}, kStone);
      cache.MarkDirtyPriority(root);
      break;
    case 3:
      cache.GetCaptureStore().BumpWorldEpoch();
      break;
    case 4:
      cache.CancelAsyncMeshWork();
      break;
    case 5:
      allocator.FreeSlotByIndex(0);
      replacement_key =
          allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
      break;
    case 6:
      Expect(allocator.Init(2),
             "waiting geometry sees actual allocator reinitialization");
      replacement_key =
          allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
      break;
    case 7:
      world.GetChunkManager().RemoveChunk(root);
      world.SetBlock({4, 4, 4}, kStone);
      chunk = world.GetChunkManager().GetChunk(root);
      break;
    case 8:
      reset_during_prepare = true;
      break;
    default:
      break;
    }
    if (lifecycle == 11)
    {
      cache.GetCaptureStore().SetLightInputsPolicy(
          MeshLightInputs::PhysicalField);
      cache.GetCaptureStore().SetLightInputsPolicy(MeshLightInputs::Baked);
    }
    const auto field =
        UChunkRelightSnapshot::CaptureSections(world, spec, {root})
            .Compute(registry);
    Expect(field.inputs_complete && field.chunks.size() == 1,
           "packed waiting fixture computes current physical output");
    chunk->ReplaceComputedLightVolume(*field.chunks[0].padded_light, true,
                                      true);
    Expect(world.RecordLightCalculation(
               field, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "packed waiting fixture installs actual physical proof");
    demand.NoteDemand(root, revision, chunk->GetLightFieldRevision(), 0, 2.0,
                      epoch, chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(root, epoch, chunk->GetIncarnation(),
                                       chunk->GetLightFieldRevision(),
                                       chunk->GetBlockIdRevision());
    std::shared_ptr<SectionRenderLightBinding> blocker;
    if (lifecycle == 9)
    {
      const glm::ivec3 other(4, 0, 0);
      const auto other_field =
          UChunkRelightSnapshot::CaptureSections(world, spec, {other})
              .Compute(registry);
      auto *other_chunk = world.GetChunkManager().GetChunk(other);
      Expect(other_field.inputs_complete && other_field.chunks.size() == 1,
             "metadata pressure fixture computes independent real field");
      other_chunk->ReplaceComputedLightVolume(
          *other_field.chunks[0].padded_light, true, true);
      Expect(world.RecordLightCalculation(
                 other_field, registry.GetDefinitionsCatalogSnapshot()) == 1,
             "metadata pressure fixture installs independent physical proof");
      const auto other_snapshot = world.CaptureRenderLightSnapshot(other);
      Expect(bool(other_snapshot), "metadata pressure has a certified source");
      blocker = resources.Prepare(epoch, other_snapshot->GeometryInputs(),
                                  *other_snapshot);
      Expect(bool(blocker),
             "actual metadata capacity is held by another geometry artifact");
    }
    if (lifecycle == 0)
      cache.DrainPendingGpuMeshes(world, registry, 8, 1000);
    else
      cache.DrainAsyncMeshResults(world, registry, 8);
    if ((lifecycle >= 1 && lifecycle <= 8) || lifecycle >= 11)
    {
      if (cache.GetPublishCount(root) != 0)
        std::cerr << "packed unexpected publication lifecycle=" << lifecycle
                  << '\n';
      Expect(
          cache.GetPublishCount(root) == 0 &&
              (lifecycle < 11 ||
               cache.GetChunkMeshRevision(root) == revision) &&
              cache.GetGeometryAwaitingLightCount() == 0 &&
              !cache.HasLiveGpuDraw(root),
          "cancelled edited superseded or reset GPU geometry cannot publish");
      Expect(replacement_key.IsValid()
                 ? allocator.OwnsStagingSlot(replacement_key) &&
                       allocator.GetFreeSlotCount() == 1
                 : allocator.GetFreeSlotCount() == 2,
             "old GPU cleanup releases its own staging slot and preserves a "
             "replacement");
      if (replacement_key.IsValid())
        allocator.ReleaseStagingSlot(replacement_key);
      continue;
    }
    if (lifecycle == 9)
    {
      Expect(cache.GetPublishCount(root) == 0 &&
                 cache.GetGeometryAwaitingLightCount() == 1 &&
                 cache.GetLastGpuKickN() == 1 &&
                 allocator.GetFreeSlotCount() == 1,
             "real metadata exhaustion retains completed packed geometry "
             "without a retry build");
      blocker.reset();
      resources.CollectRetired();
      glFinish();
      resources.CollectRetired();
      cache.DrainAsyncMeshResults(world, registry, 8);
    }
    const auto *published = allocator.GetSlot(root);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocator.GetQuadSsbo());
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(after),
                       after.data());
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    Expect(published && published->generation == generation &&
               published->QuadCount == 6 && cache.HasLiveGpuDraw(root) &&
               cache.GetPublishCount(root) == 1 &&
               cache.GetLastGpuKickN() == 1 && cache.GetLastGpuFinishN() == 1 &&
               cache.GetGeometryAwaitingLightCount() == 0 &&
               std::memcmp(before.data(), after.data(), sizeof(before)) == 0,
           "physical completion publishes original packed slot without compute "
           "resubmission");
    const auto binding = cache.GetPublishedRenderLightBinding(root);
    Expect(binding && binding->IsLive(),
           "late packed publication owns an actual GPU field");
    ProbeCertifiedBinding(resources, binding);
    if (lifecycle == 10)
      Expect(chunk->GetLightFieldRevision() == captured_light_revision &&
                 std::all_of(field.chunks[0].padded_light->cells.begin(),
                             field.chunks[0].padded_light->cells.end(),
                             [](uint8_t cell) { return cell == 0; }),
             "completed zero field admits retained packed geometry without a "
             "data revision bump");
    for (int tick = 0; tick < 4; ++tick)
    {
      const auto stats =
          cache.RebuildDirtyChunksWithStats(world, registry, 8, 1, false, 0);
      Expect(stats.Scheduled == 0 && stats.SyncRebuilt == 0 &&
                 cache.GetPublishCount(root) == 1 && !cache.HasPendingDirty(),
             "late packed physical pairing converges without historical light "
             "remesh");
    }
  }
}
#endif

} // namespace decor_mesh_test
