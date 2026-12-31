#include "Test/DecorMesh/DecorMeshTestCommon.h"

namespace decor_mesh_test
{

#if defined(SECTION_LIGHT_BINDING_DRIVER)
struct GpuBatchStorageCalls
{
  GpuBatchStorageCalls(size_t refuse_allocation = 0, size_t refuse_upload = 0)
      : RefuseAllocation(refuse_allocation), RefuseUpload(refuse_upload)
  {
    Active = this;
    __glewBufferData = Allocate;
    __glewBufferSubData = Upload;
    __glewDispatchCompute = Dispatch;
    __glewGetBufferSubData = Read;
  }
  ~GpuBatchStorageCalls()
  {
    __glewBufferData = OriginalAllocate;
    __glewBufferSubData = OriginalUpload;
    __glewDispatchCompute = OriginalDispatch;
    __glewGetBufferSubData = OriginalRead;
    Active = nullptr;
  }
  size_t allocations{}, uploads{}, dispatches{}, last_upload_live{}, first_dispatch_live{};
  size_t reads{}, refuse_after_read{}, corrupt_index_read{};
  size_t cpu_refuse_after_last_upload{SIZE_MAX}, attempts_at_refused_upload{SIZE_MAX};
  uint32_t rect_count{};
  std::array<size_t, 4> read_bytes{}, read_live{};
  const cutum::UChunkMeshCache *delivery_cache{};
  std::array<cutum::ChunkMeshCaptureAdmissionTestAccess::DeliveryStorage, 2> deliveries{};
  size_t delivery_observations{};

private:
  const size_t RefuseAllocation, RefuseUpload;
  PFNGLBUFFERDATAPROC OriginalAllocate = __glewBufferData;
  PFNGLBUFFERSUBDATAPROC OriginalUpload = __glewBufferSubData;
  PFNGLDISPATCHCOMPUTEPROC OriginalDispatch = __glewDispatchCompute;
  PFNGLGETBUFFERSUBDATAPROC OriginalRead = __glewGetBufferSubData;
  static inline GpuBatchStorageCalls *Active{};

  static void GLAPIENTRY Allocate(GLenum target, GLsizeiptr size, const void *source, GLenum usage)
  {
    auto &calls = *Active;
    if (target == GL_SHADER_STORAGE_BUFFER && ++calls.allocations == calls.RefuseAllocation)
      size = -1;
    calls.OriginalAllocate(target, size, source, usage);
  }
  static void GLAPIENTRY Upload(GLenum target, GLintptr offset, GLsizeiptr size, const void *source)
  {
    auto &calls = *Active;
    bool refused = false;
    if (target == GL_SHADER_STORAGE_BUFFER)
    {
      calls.last_upload_live = observation::Snapshot().live;
      refused = ++calls.uploads == calls.RefuseUpload;
      if (refused)
        size = -1;
    }
    calls.OriginalUpload(target, offset, size, source);
    if (refused && calls.cpu_refuse_after_last_upload != SIZE_MAX)
    {
      std::lock_guard lock(observation::StateMutex);
      calls.attempts_at_refused_upload = observation::State.attempts;
      observation::State.fail_after = observation::State.attempts + calls.cpu_refuse_after_last_upload;
    }
  }
  static void GLAPIENTRY Dispatch(GLuint x, GLuint y, GLuint z)
  {
    auto &calls = *Active;
    if (calls.dispatches++ == 0)
      calls.first_dispatch_live = observation::Snapshot().live;
    calls.OriginalDispatch(x, y, z);
  }
  static void GLAPIENTRY Read(GLenum target, GLintptr offset, GLsizeiptr size, void *out)
  {
    auto &calls = *Active;
    calls.OriginalRead(target, offset, size, out);
    if (target != GL_SHADER_STORAGE_BUFFER)
      return;
    const auto n = calls.reads++;
    if (calls.delivery_cache && n % 4 == 1 && calls.delivery_observations < calls.deliveries.size())
      calls.deliveries[calls.delivery_observations++] =
          cutum::ChunkMeshCaptureAdmissionTestAccess::InspectDelivery(*calls.delivery_cache);
    if (n >= calls.read_bytes.size())
      return;
    calls.read_bytes[n] = static_cast<size_t>(size);
    calls.read_live[n] = observation::Snapshot().live;
    if (n == 0 && size == 4 * sizeof(uint32_t))
      calls.rect_count = static_cast<uint32_t *>(out)[0];
    if (n == 3 && calls.corrupt_index_read)
      static_cast<uint32_t *>(out)[0] = std::numeric_limits<uint32_t>::max();
    if (calls.refuse_after_read == n + 1)
    {
      std::lock_guard lock(observation::StateMutex);
      observation::State.fail_after = observation::State.attempts;
    }
  }
};

void TestGpuBatchStorage(const cutum::ChunkMeshSnapshot &snapshot,
                         cutum::UBlockRegistry &registry, const cutum::BlockDefinitionCatalog *catalog)
{
  using namespace cutum;
  const ComputeBufferBindings<5> restore;
  GLint alignment{}, caller_program{};
  glGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, &alignment);
  glGetIntegerv(GL_CURRENT_PROGRAM, &caller_program);
  Expect(alignment > 0, "batch storage fixture queries caller binding alignment");
  GLuint sentinel{};
  glGenBuffers(1, &sentinel);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, sentinel);
  glBufferData(GL_SHADER_STORAGE_BUFFER, alignment * 2, nullptr, GL_STATIC_DRAW);
  glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 4, sentinel, alignment, alignment);
  const auto bindings_preserved = [&] {
    GLint actual{}, indexed{}, program{};
    GLint64 offset{}, size{};
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &actual);
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, 4, &indexed);
    glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START, 4, &offset);
    glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE, 4, &size);
    return GLuint(actual) == sentinel && GLuint(indexed) == sentinel &&
        offset == alignment && size == alignment && program == caller_program &&
        glGetError() == GL_NO_ERROR;
  };
  const auto collect = [](const GpuGreedyEmitState &state) {
    TerrainGpuBufferCensus census;
    InspectGpuOpaqueEmitBuffers(state, TerrainGpuBufferRole::GreedyCompute, census);
    return census.Read();
  };
  GpuGreedyEmitState state;
  std::vector<GreedyMeshBatch> batches;
  const auto build = [&] {
    return TryGpuOpaqueEmitToBatches(state, snapshot, registry, snapshot.coord, batches, catalog);
  };
  size_t num_allocations{};
  {
    GpuBatchStorageCalls calls;
    Expect(build() && bindings_preserved() && calls.dispatches == 3 && calls.uploads == 4,
           "cold batch emission publishes after four uploads and restores caller state");
    num_allocations = calls.allocations;
  }
  const auto live = collect(state);
  constexpr size_t expected_extent =
      (kGpuFaceVisibilityVolume + CHUNK_VOLUME + (CHUNK_VOLUME + 1) / 2 +
       (kGpuLightPadVolume + 3) / 4 + 4) * sizeof(uint32_t) +
      kGpuRectsSsboBytes + kMaxGpuRects * (4 * 10 * sizeof(float) + 6 * sizeof(uint32_t));
  Expect(num_allocations == 8 && live.total.objects == 8 &&
             live.total.bytes == expected_extent && !live.failedQueries,
         "all eight fixed logical GL stores exist after cold batch emission");
  DestroyGpuOpaqueEmit(state);
  Expect(!collect(state).references, "cold batch stores retire with their owner");
  for (size_t prefix = 1; prefix <= num_allocations; ++prefix)
  {
    GpuBatchStorageCalls refused(prefix);
    Expect(!build() && batches.empty() && !refused.dispatches &&
               !collect(state).references && bindings_preserved(),
           "every refused GL allocation rolls back before compute");
  }
  Expect(build() && bindings_preserved(), "batch state retries after buffer allocation refusal");
  for (size_t upload = 1; upload <= 4; ++upload)
  {
    GpuBatchStorageCalls refused(0, upload);
    Expect(!build() && batches.empty() && !refused.allocations && !refused.dispatches &&
               collect(state).total.bytes == live.total.bytes && bindings_preserved(),
           "refused uploads prevent stale draw data while retaining owned GL stores");
  }
  std::vector<GreedyMeshBatch>().swap(batches);
  observation::Counts allocations;
  size_t upload_live{}, dispatch_live{};
  {
    GpuBatchStorageCalls warm;
    observation::Scope observe;
    Expect(build() && warm.allocations == 0 && warm.uploads == 4 &&
               warm.dispatches == 3 && bindings_preserved(),
           "warm batch emission reuses its GL stores after upload refusal");
    allocations = observation::Snapshot();
    upload_live = warm.last_upload_live;
    dispatch_live = warm.first_dispatch_live;
    std::vector<GreedyMeshBatch>().swap(batches);
    Expect(observation::Snapshot().live == 0, "batch CPU backing retires after output release");
  }
  const size_t palette_bytes = kGpuBlockTypePaletteCapacity * sizeof(BlockId);
  Expect(upload_live > dispatch_live && dispatch_live == palette_bytes &&
             allocations.live && allocations.peak > upload_live,
         "only the CPU palette remains live when compute begins");
  for (size_t prefix = 0; prefix < allocations.attempts; ++prefix)
  {
    bool caught = false;
    {
      observation::Scope refused(prefix);
      try
      {
        (void)build();
      }
      catch (const std::bad_alloc &)
      {
        caught = true;
      }
      Expect(caught && batches.empty() && observation::Snapshot().live == 0 &&
                 bindings_preserved(), "a refused CPU allocation leaves no partial batch or binding");
    }
  }
  Expect(build() && bindings_preserved(), "batch emission recovers after CPU allocation refusal");
  DestroyGpuOpaqueEmit(state);
  glDeleteBuffers(1, &sentinel);
  std::cout << "gpu_batch_storage objects=" << live.total.objects
            << " logical_bytes=" << live.total.bytes << " upload_live=" << upload_live
            << " dispatch_live=" << dispatch_live << " cpu_peak=" << allocations.peak
            << " cpu_prefixes=" << allocations.attempts
            << " gpu_prefixes=" << num_allocations << " upload_prefixes=4\n";
}

void TestDenseGpuBatchReadback(cutum::UBlockRegistry &registry,
                               const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 coord(0, -3, 0);
  const auto origin = coord * CHUNK_SIZE;
  // Alternating cutout materials expose every shared face. One isolated
  // stone touches a solid cutout and contributes four net rectangles.
  for (int n = 0; n < 2730; ++n)
  {
    const glm::ivec3 p(n % CHUNK_SIZE, (n / CHUNK_SIZE) % CHUNK_SIZE,
                       n / (CHUNK_SIZE * CHUNK_SIZE));
    world.SetBlock(origin + p, (p.x + p.y + p.z) % 2 ? kSolidCutout : kTransparentCutout);
  }
  world.SetBlock(origin + glm::ivec3(1, 0, 11), kStone);
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  const auto snapshot = ChunkMeshSnapshot::Capture(world, coord, 1);
  const auto oracle = UGreedyMesher::BuildChunkMesh(snapshot, registry, catalog.get());
  Expect(oracle.size() == kMaxGpuRects, "independent CPU profile reaches the exact GPU rectangle limit");
  std::unordered_map<BlockId, size_t> expected;
  for (const auto &face : oracle)
    ++expected[face.Id];

  GpuGreedyEmitState state;
  {
    const ComputeBufferBindings<5> restore;
    Expect(EnsureGpuOpaqueEmit(state), "dense batch fixture initializes the GL programs");
  }
  std::vector<GreedyMeshBatch> batches;
  const auto build = [&](const ChunkMeshSnapshot &input) {
    return TryGpuOpaqueEmitToBatches(state, input, registry, coord, batches, catalog.get());
  };
  Expect(build(snapshot), "dense batch fixture prepares the owned GL stores");
  std::vector<GreedyMeshBatch>().swap(batches);
  const auto upper = GpuOpaqueBatchReadbackStorageUpper(kMaxGpuRects, expected.size());
  Expect(upper.supported && !upper.overflow &&
             !GpuOpaqueBatchReadbackStorageUpper(kMaxGpuRects + 1, expected.size()).supported,
         "desktop readback upper belongs to a valid rectangular result");
  observation::Counts measured;
  std::array<size_t, 4> read_live{};
  {
    GpuBatchStorageCalls calls;
    observation::Scope observe;
    Expect(build(snapshot) && calls.rect_count == kMaxGpuRects && calls.reads == 4 &&
               calls.dispatches == 3 && calls.allocations == 0,
           "driver emits the exact-limit fixture from warm stores");
    measured = observation::Snapshot();
    read_live = calls.read_live;
    const size_t vertices = 4 * kMaxGpuRects * sizeof(GreedyMeshVertex);
    Expect(calls.read_bytes == std::array<size_t, 4>{16, size_t(kGpuRectsSsboBytes),
               4 * kMaxGpuRects * 10 * sizeof(float), 6 * kMaxGpuRects * sizeof(uint32_t)} &&
               read_live[2] < calls.read_bytes[2] + calls.read_bytes[1] &&
               read_live[3] >= vertices + calls.read_bytes[3] &&
               read_live[3] < vertices + calls.read_bytes[3] + calls.read_bytes[2] / 2,
           "material and vertex readback arrays retire before the next readback stage");
    Expect(measured.peak <= upper.requested && measured.peak > read_live[3] &&
               batches.size() == expected.size() && batches.capacity() == batches.size(),
           "readback peak fits the named upper and output reserves exact slots");
    for (const auto &batch : batches)
    {
      const auto count = expected.at(batch.blockId);
      Expect(batch.vertices.size() == 4 * count && batch.indices.size() == 6 * count &&
                 batch.vertices.capacity() == batch.vertices.size() &&
                 batch.indices.capacity() == batch.indices.size(),
             "material group reserves exactly the independent geometry count");
      for (size_t n = 0; n < count; ++n)
      {
        const auto face = batch.vertices[4 * n].faceIndex;
        const bool forward = face == 0 || face == 1 || face == 4;
        const auto winding = forward ? std::array<uint32_t, 6>{0,1,2,0,2,3}
                                     : std::array<uint32_t, 6>{0,3,2,0,2,1};
        for (size_t i = 0; i < 6; ++i)
          Expect(batch.indices[6 * n + i] == 4 * n + winding[i],
                 "material-local indices preserve the actual face winding");
      }
    }
    std::vector<GreedyMeshBatch>().swap(batches);
    Expect(observation::Snapshot().live == 0, "dense output releases all CPU requests");
  }
  for (size_t prefix = 0; prefix < measured.attempts; ++prefix)
  {
    observation::Scope refused(prefix);
    bool caught = false;
    try { (void)build(snapshot); }
    catch (const std::bad_alloc &) { caught = true; }
    Expect(caught && batches.empty() && observation::Snapshot().live == 0,
           "every dense allocation refusal retires all work before returning");
  }
  {
    GpuBatchStorageCalls malformed;
    malformed.corrupt_index_read = 1;
    Expect(!build(snapshot) && batches.empty() && malformed.reads == 4,
           "an invalid GPU index does not deliver a partial material batch");
  }
  world.SetBlock(origin + glm::ivec3(5, 0, 11), kStone);
  const auto overflow = ChunkMeshSnapshot::Capture(world, coord, 2);
  Expect(UGreedyMesher::BuildChunkMesh(overflow, registry, catalog.get()).size() == kMaxGpuRects + 4,
         "independent CPU profile keeps every rectangle past the GPU limit");
  {
    GpuBatchStorageCalls refused;
    Expect(!build(overflow) && batches.empty() && refused.rect_count > kMaxGpuRects &&
               refused.dispatches == 2 && refused.reads == 1,
           "over-limit GPU result stops before any rectangle, vertex or index readback");
  }
  Expect(build(snapshot) && glGetError() == GL_NO_ERROR, "exact-limit mesh retries after every control");
  DestroyGpuOpaqueEmit(state);
  std::cout << "gpu_dense_readback rectangles=" << kMaxGpuRects << " materials=" << expected.size()
            << " cpu_peak=" << measured.peak << " upper=" << upper.requested
            << " output=" << measured.live << " prefixes=" << measured.attempts
            << " materials_read_live=" << read_live[1] << " vertices_read_live=" << read_live[2]
            << " indices_read_live=" << read_live[3] << " overflow_cpu_rectangles=" << kMaxGpuRects + 4 << '\n';
}

void TestGpuBatchDeliveryRetry(cutum::UBlockRegistry &registry,
                               const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  using Access = ChunkMeshCaptureAdmissionTestAccess;
  const glm::ivec3 coord(0, -3, 0), suffix(2, -3, 0), queued(4, -3, 0);
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(3), kStone);
  world.SetBlock(suffix * CHUNK_SIZE + glm::ivec3(3), kStone);
  world.SetBlock(queued * CHUNK_SIZE + glm::ivec3(3), kStone);
  UGpuGreedyMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  Access::OpenAsyncBuilder(cache);
  const auto submit = [&](glm::ivec3 position) {
    cache.MarkDirty(position);
    return Access::ScheduleCpu(cache, Access::CaptureOwned(cache, world, position), registry) ==
        MeshEnqueueResult::Accepted && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5));
  };
  Expect(submit(coord), "original batch is captured and processed by the worker");
  Expect(Access::DrainCpuDeliveries(cache, world, registry) == 1 &&
             cache.HasDrawableGreedyMesh(coord), "first GPU batch is accepted as old visible geometry");
  const auto previous = cache.GetPublishCount(coord);
  const auto *prior = Access::SynchronousMeshVertices(cache, coord);
  world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4, 3, 3), kStone);
  Expect(submit(coord) && submit(suffix), "queue replacement and later batch in delivery order");
  Access::ParkCompletedCpuBatch(cache);
  Expect(Access::ReturnedCpuBatchSize(cache) == 2, "two real worker deliveries own pending snapshots");
  const auto *first = Access::ReturnedSnapshot(cache, 0);
  const auto *second = Access::ReturnedSnapshot(cache, 1);
  Expect(first && first->coord == coord && second && second->coord == suffix,
         "pending captures are the original worker payloads");
  Expect(submit(queued), "a third delivery stays in the worker ring during this batch");
  Access::DeliveryStorage during_refusal{};
  {
    GpuBatchStorageCalls refused;
    refused.delivery_cache = &cache;
    refused.refuse_after_read = 2;
    observation::Scope observe;
    Expect(Access::DrainCpuDeliveries(cache, world, registry) == 0 && refused.reads == 2 &&
               refused.delivery_observations == 1 && observation::Snapshot().refusals == 1 &&
               observation::Snapshot().live == 0,
           "readback allocation refusal returns control to the delivery owner");
    during_refusal = refused.deliveries[0];
  }
  Expect(during_refusal.active_index == 0 && during_refusal.local_count == 2 &&
             during_refusal.parked_count == 0 && during_refusal.slots.requested ==
                 2 * sizeof(MeshBuildResult) + NameStorageAlignmentSlack(2 * sizeof(MeshBuildResult)) &&
             during_refusal.current.requested >= sizeof(ChunkMeshSnapshot) &&
             during_refusal.suffix.requested >= sizeof(ChunkMeshSnapshot) &&
             during_refusal.ready_count == 1 && during_refusal.ready_credits == 1 &&
             during_refusal.ready_backing.requested >= sizeof(ChunkMeshSnapshot) &&
             during_refusal.inactive_count > 0 && during_refusal.inactive_backing.requested > 0,
         "current, later, worker-ready and inactive ring owners are visible at the actual readback");
  Expect(Access::ReturnedCpuBatchSize(cache) == 2 && Access::ReturnedSnapshot(cache, 0) == first &&
             Access::ReturnedSnapshot(cache, 1) == second && cache.GetPublishCount(coord) == previous &&
             Access::SynchronousMeshVertices(cache, coord) == prior,
         "allocation refusal preserves both input owners and previous visible backing");
  const auto parked = Access::InspectDelivery(cache);
  Expect(!parked.local_count && parked.parked_count == 2 &&
             parked.parked.requested == during_refusal.slots.requested +
                 during_refusal.current.requested + during_refusal.suffix.requested &&
             parked.ready_backing.requested == during_refusal.ready_backing.requested,
         "the same delivery backing follows the batch into the parked owner");
  Access::DeliveryStorage with_prefix{};
  {
    GpuBatchStorageCalls recovered;
    recovered.delivery_cache = &cache;
    Expect(Access::DrainCpuDeliveries(cache, world, registry) == 2 &&
               !Access::ReturnedCpuBatchSize(cache) && cache.GetPublishCount(coord) > previous &&
               cache.HasDrawableGreedyMesh(suffix) && recovered.delivery_observations == 2,
           "normal drain retries the same two inputs");
    with_prefix = recovered.deliveries[1];
  }
  Expect(with_prefix.active_index == 1 && with_prefix.local_count == 2 &&
             !with_prefix.prefix_payloads && with_prefix.prefix.requested > 0 &&
             with_prefix.prefix.requested < sizeof(ChunkMeshSnapshot) &&
             with_prefix.suffix.requested == 0 && with_prefix.ready_count == 1,
         "the consumed prefix retains its map backing and retires its geometry and credit before the next readback");
  Expect(Access::DrainCpuDeliveries(cache, world, registry) == 1 &&
             cache.HasDrawableGreedyMesh(queued), "the remaining worker result reaches the normal drain");
  const auto empty = Access::InspectDelivery(cache);
  Expect(!empty.ready_count && empty.inactive_count == during_refusal.inactive_count + 1 &&
             empty.inactive_backing.requested > during_refusal.inactive_backing.requested,
         "the emptied worker ring retains its constructed map backing");
  std::cout << "gpu_readback_delivery_retry preserved_prior=1 retained_snapshots=2 recovered=2"
            << " local_slots=" << during_refusal.slots.requested
            << " suffix=" << during_refusal.suffix.requested
            << " ready_backing=" << during_refusal.ready_backing.requested
            << " inactive_slots=" << during_refusal.inactive_count
            << " inactive_backing=" << during_refusal.inactive_backing.requested
            << " parked=" << parked.parked.requested << " prefix=" << with_prefix.prefix.requested << '\n';
}

struct GpuFallbackDeliveryReceipt
{
  explicit GpuFallbackDeliveryReceipt(const cutum::MeshBuildResult &result)
      : snapshot(result.PendingSnapshot.get()), catalog(result.InputCatalog.get()),
        geometry_catalog(result.GeometryInputs.catalog.get()), credit(result.ResultCredit.get()),
        retry(result.RetryAllowed.get()), stamps(Identity(result))
  {
    Expect(snapshot && catalog && catalog == geometry_catalog && credit && credit->Held() &&
               retry && retry->load() && result.GpuExtractPending &&
               result.batches.capacity() == 0,
           "the worker transfers a deferred snapshot and pinned catalog with a live result credit");
    std::memcpy(bytes.data(), snapshot, bytes.size());
  }

  bool Matches(const cutum::MeshBuildResult &result) const
  {
    return result.PendingSnapshot.get() == snapshot && result.InputCatalog.get() == catalog &&
           result.GeometryInputs.catalog.get() == geometry_catalog &&
           result.ResultCredit.get() == credit && credit->Held() &&
           result.RetryAllowed.get() == retry && retry->load() &&
           result.coord == snapshot->coord && result.GpuExtractPending && result.batches.capacity() == 0 &&
           result.ProvisionalLightPreview == snapshot->provisionalLightPreview &&
           Identity(result) == stamps && std::memcmp(bytes.data(), snapshot, bytes.size()) == 0;
  }

  const cutum::ChunkMeshSnapshot *snapshot;
  const cutum::BlockDefinitionCatalog *catalog;
  const cutum::BlockDefinitionCatalog *geometry_catalog;
  const cutum::UPipelineCreditGuard *credit;
  const std::atomic<bool> *retry;

private:
  using Stamps = std::array<uint64_t, 7>;
  static Stamps Identity(const cutum::MeshBuildResult &result)
  {
    return {result.jobId, result.submitEpoch, result.sourceRevision, result.sourceWorldEpoch,
            result.sourceCaptureGeneration, result.stageTrace.job_id, result.stageTrace.world_epoch};
  }

  Stamps stamps;
  std::array<unsigned char, sizeof(cutum::ChunkMeshSnapshot)> bytes;
};

void TestGpuCacheFallbackDelivery(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  using Access = ChunkMeshCaptureAdmissionTestAccess;
  const gpu_legacy_face_fixture::MaskEnvironment mask_environment;
  gpu_legacy_face_fixture::MaskEnvironment::Set("0");
  const glm::ivec3 coord(0, -3, 0), suffix(2, -3, 0);
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(3), kStone);
  world.SetBlock(suffix * CHUNK_SIZE + glm::ivec3(3), kStone);
  UGpuGreedyMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  Access::OpenAsyncBuilder(cache);
  const auto submit = [&](glm::ivec3 position) {
    cache.MarkDirty(position);
    return Access::ScheduleCpu(cache, Access::CaptureOwned(cache, world, position), registry) ==
        MeshEnqueueResult::Accepted && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5));
  };

  Expect(submit(coord), "worker builds the initial deferred GPU delivery");
  {
    GpuBatchStorageCalls initial;
    Expect(Access::DrainCpuDeliveries(cache, world, registry) == 1 &&
               cache.HasDrawableGreedyMesh(coord) && initial.uploads == 4 &&
               initial.dispatches == 3 && initial.reads == 4,
           "initial publication warms the actual GPU batch path and installs previous geometry");
  }
  const auto previous = cache.GetPublishCount(coord);
  const auto &prior_batches = Access::PublishedBatchesAt(cache, coord);
  Expect(prior_batches.size() == 1 && prior_batches.front().vertices.size() == 24 &&
             prior_batches.front().indices.size() == 36,
         "the previous publication owns one complete stone cube");
  const auto *prior = prior_batches.data();
  const auto *prior_vertices = prior->vertices.data();
  const auto *prior_indices = prior->indices.data();
  std::array<unsigned char, 24 * sizeof(GreedyMeshVertex)> old_vertices;
  std::array<unsigned char, 36 * sizeof(uint32_t)> old_indices;
  std::memcpy(old_vertices.data(), prior_vertices, old_vertices.size());
  std::memcpy(old_indices.data(), prior_indices, old_indices.size());
  const auto baseline_credits = UPipelineAdmission::Get().ResultPendingBytes();

  world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kTransparentCutout);
  Expect(submit(coord) && submit(suffix), "real worker creates replacement and suffix deliveries");
  Access::ParkCompletedCpuBatch(cache);
  Expect(Access::ReturnedCpuBatchSize(cache) == 2, "the first and second worker results are parked");
  const auto *head = &Access::ReturnedResultAt(cache, 0);
  const auto *tail = &Access::ReturnedResultAt(cache, 1);
  const GpuFallbackDeliveryReceipt first(*head), second(*tail);
  const auto revision = head->sourceRevision;
  const auto suffix_revision = tail->sourceRevision;
  const bool provisional_light_preview = first.snapshot->provisionalLightPreview;
  const auto pending_credits = UPipelineAdmission::Get().ResultPendingBytes();
  Expect(first.snapshot->coord == coord && second.snapshot->coord == suffix &&
             head->jobId != 0 && tail->jobId != 0 && head->jobId != tail->jobId &&
             head->ProvisionalLightPreview == provisional_light_preview &&
             pending_credits > baseline_credits,
         "the worker preserves delivery identities, result credits and the capture's preview flag");

  size_t extract_attempts{}, batch_attempts{};
  std::vector<GreedyMeshBatch> expected;
  {
    const auto logical_extractions = backend.GetComputeDispatchCount();
    observation::Scope observe;
    {
      const auto quads = backend.BuildChunkMesh(*first.snapshot, registry, first.catalog);
      extract_attempts = observation::Snapshot().attempts;
      const auto num_faces = [&](BlockId id) {
        return std::count_if(quads.begin(), quads.end(), [id](const auto &q) { return q.Id == id; });
      };
      Expect(quads.size() == 12 && num_faces(kStone) == 6 && num_faces(kTransparentCutout) == 6 &&
                 backend.GetComputeDispatchCount() == logical_extractions + 1 &&
                 UGpuGreedyMesher::ConsumeMaskReadbackCount() == 0,
             "the same snapshot produces 12 CPU faces without a mask readback");
    }
    Expect(extract_attempts > 0 && observation::Snapshot().blocks == 0,
           "measure the CPU extraction allocation attempts to their final release");
  }
  {
    const auto quads = backend.BuildChunkMesh(*first.snapshot, registry, first.catalog);
    {
      observation::Scope observe;
      {
        std::vector<GreedyMeshBatch> batches;
        Expect(BuildGreedyFaceBatches(quads, registry, coord, batches, first.catalog),
               "the pinned-catalog conversion produces both material groups");
        batch_attempts = observation::Snapshot().attempts;
      }
      Expect(batch_attempts > 0 && observation::Snapshot().blocks == 0,
             "measure the conversion allocations without counting its retained input");
    }
    Expect(BuildGreedyFaceBatches(quads, registry, coord, expected, first.catalog) && expected.size() == 2,
           "produce the geometry and material comparison for the eventual publication");
    // ApplyMeshResult marks vertices from the capture's provisional-light state.
    for (auto &batch : expected)
      for (auto &vertex : batch.vertices)
        vertex.lightPreview = provisional_light_preview ? 1.0f : 0.0f;
  }

  for (size_t prefix = 0; prefix < extract_attempts + batch_attempts; ++prefix)
  {
    const auto logical_extractions = backend.GetComputeDispatchCount();
    {
      GpuBatchStorageCalls refuse(0, 4);
      refuse.cpu_refuse_after_last_upload = prefix;
      observation::Scope observe;
      const auto consumed = Access::DrainCpuDeliveries(cache, world, registry, 1);
      const auto observed = observation::Snapshot();
      Expect(consumed == 0 && refuse.allocations == 0 && refuse.uploads == 4 &&
                 refuse.dispatches == 0 && refuse.reads == 0 &&
                 refuse.attempts_at_refused_upload != SIZE_MAX &&
                 observed.attempts == refuse.attempts_at_refused_upload + prefix + 1 &&
                 observed.refusals == 1 && observed.live == 0 && observed.blocks == 0 &&
                 backend.GetComputeDispatchCount() == logical_extractions + 1 &&
                 UGpuGreedyMesher::ConsumeMaskReadbackCount() == 0 && glGetError() == GL_NO_ERROR,
             "one actual fallback allocation is refused after the last GPU upload is rejected");
    }
    Expect(Access::ReturnedCpuBatchSize(cache) == 2 && &Access::ReturnedResultAt(cache, 0) == head &&
               &Access::ReturnedResultAt(cache, 1) == tail && first.Matches(*head) && second.Matches(*tail) &&
               Access::TracksSource(cache, coord, revision) &&
               Access::TracksSource(cache, suffix, suffix_revision) &&
               UPipelineAdmission::Get().ResultPendingBytes() == pending_credits,
           "the refusal preserves both result headers, input bytes, catalog, credit and retry owners");
    const auto &published = Access::PublishedBatchesAt(cache, coord);
    Expect(cache.GetPublishCount(coord) == previous && cache.HasDrawableGreedyMesh(coord) &&
               cache.GetPublishCount(suffix) == 0 && published.size() == 1 && published.data() == prior &&
               prior->vertices.size() == 24 && prior->indices.size() == 36 &&
               prior->vertices.data() == prior_vertices && prior->indices.data() == prior_indices &&
               std::memcmp(old_vertices.data(), prior_vertices, old_vertices.size()) == 0 &&
               std::memcmp(old_indices.data(), prior_indices, old_indices.size()) == 0,
           "the refusal leaves old drawable geometry and its publication count intact");
  }

  std::cout << "gpu_cache_fallback_prefixes extract=" << extract_attempts
            << " batch=" << batch_attempts << " preserved_inputs=2 preserved_prior=1\n";
  {
    const auto logical_extractions = backend.GetComputeDispatchCount();
    GpuBatchStorageCalls fallback(0, 4);
    Expect(Access::DrainCpuDeliveries(cache, world, registry, 1) == 1 &&
               fallback.allocations == 0 && fallback.uploads == 4 && fallback.reads == 0 &&
               fallback.dispatches == 0 && backend.GetComputeDispatchCount() == logical_extractions + 1 &&
               UGpuGreedyMesher::ConsumeMaskReadbackCount() == 0 && glGetError() == GL_NO_ERROR,
           "the same delivery now completes the same CPU fallback through the cache");
  }
  const auto &recovered = Access::PublishedBatchesAt(cache, coord);
  Expect(cache.GetPublishCount(coord) == previous + 1 && cache.HasDrawableGreedyMesh(coord) &&
             !Access::TracksSource(cache, coord, revision) && recovered.size() == 2 &&
             recovered.capacity() == 2,
         "normal retry replaces the previous draw in one publication and retires the head owner");
  constexpr std::pair<const char *, float GreedyMeshVertex::*> attributes[] = {
      {"px", &GreedyMeshVertex::px}, {"py", &GreedyMeshVertex::py}, {"pz", &GreedyMeshVertex::pz},
      {"faceIndex", &GreedyMeshVertex::faceIndex}, {"u", &GreedyMeshVertex::u}, {"v", &GreedyMeshVertex::v},
      {"skyLight", &GreedyMeshVertex::skyLight}, {"blockLight", &GreedyMeshVertex::blockLight},
      {"wetness", &GreedyMeshVertex::wetness}, {"lightPreview", &GreedyMeshVertex::lightPreview}};
  bool streams_match = true;
  for (const auto &reference : expected)
  {
    const auto batch = std::find_if(recovered.begin(), recovered.end(),
                                    [&](const auto &item) { return item.blockId == reference.blockId; });
    if (batch == recovered.end())
    {
      std::cerr << "gpu_cache_fallback_material missing_id=" << reference.blockId << '\n';
      streams_match = false;
      continue;
    }
    const bool cutout = reference.blockId == kTransparentCutout;
    const auto indices = std::mismatch(batch->indices.begin(), batch->indices.end(),
                                       reference.indices.begin(), reference.indices.end());
    const auto vertices = std::mismatch(batch->vertices.begin(), batch->vertices.end(),
                                        reference.vertices.begin(), reference.vertices.end(),
                                        [&](const auto &a, const auto &b)
    {
      for (const auto &attribute : attributes)
        if ((a.*attribute.second) != (b.*attribute.second))
          return false;
      return true;
    });
    const bool indices_match = indices.first == batch->indices.end() &&
                               indices.second == reference.indices.end();
    const bool vertices_match = vertices.first == batch->vertices.end() &&
                                vertices.second == reference.vertices.end();
    const bool material_matches = (cutout || reference.blockId == kStone) &&
                                  batch->Transparent == cutout && batch->AlphaCutout == cutout;
    const bool storage_matches = batch->vertices.size() == 24 && batch->vertices.capacity() == 24 &&
                                 batch->indices.size() == 36 && batch->indices.capacity() == 36;
    std::cout << "gpu_cache_fallback_material id=" << reference.blockId
              << " vertices=" << batch->vertices.size() << '/' << batch->vertices.capacity()
              << " reference_vertices=" << reference.vertices.size() << '/' << reference.vertices.capacity()
              << " indices=" << batch->indices.size() << '/' << batch->indices.capacity()
              << " reference_indices=" << reference.indices.size() << '/' << reference.indices.capacity()
              << " transparent=" << batch->Transparent << " cutout=" << batch->AlphaCutout
              << " expected_flags=" << cutout << " capture_provisional_preview=" << provisional_light_preview
              << " material_matches=" << material_matches << " storage_matches=" << storage_matches
              << " indices_match=" << indices_match << " vertices_match=" << vertices_match << '\n';
    if (indices.first != batch->indices.end() && indices.second != reference.indices.end())
      std::cout << "gpu_cache_fallback_first_index id=" << reference.blockId
                << " index=" << indices.first - batch->indices.begin()
                << " actual=" << *indices.first << " expected=" << *indices.second << '\n';
    if (vertices.first != batch->vertices.end() && vertices.second != reference.vertices.end())
    {
      for (const auto &[name, member] : attributes)
        if ((*vertices.first).*member != (*vertices.second).*member)
          std::cout << "gpu_cache_fallback_first_vertex id=" << reference.blockId
                    << " vertex=" << vertices.first - batch->vertices.begin() << " attr=" << name
                    << " actual=" << (*vertices.first).*member
                    << " expected=" << (*vertices.second).*member << '\n';
    }
    streams_match &= material_matches && storage_matches && indices_match && vertices_match;
  }
  Expect(streams_match, "published opaque and cutout streams have exact capacity, indices and vertex attributes");
  const auto suffix_credits = UPipelineAdmission::Get().ResultPendingBytes();
  Expect(Access::ReturnedCpuBatchSize(cache) == 1 && second.Matches(Access::ReturnedResultAt(cache, 0)) &&
             Access::TracksSource(cache, suffix, suffix_revision) && cache.GetPublishCount(suffix) == 0 &&
             suffix_credits > baseline_credits && suffix_credits < pending_credits,
         "head publication leaves the original suffix owner pending with its credit");
  Expect(Access::DrainCpuDeliveries(cache, world, registry, 1) == 1 &&
             Access::ReturnedCpuBatchSize(cache) == 0 && cache.GetPublishCount(suffix) == 1 &&
             cache.HasDrawableGreedyMesh(suffix) &&
             UPipelineAdmission::Get().ResultPendingBytes() == baseline_credits,
         "the ordinary drain independently publishes the suffix and releases its credit");
  std::cout << "gpu_cache_fallback_delivery extract_prefixes=" << extract_attempts
            << " batch_prefixes=" << batch_attempts << " input_owners=2 preserved_prior=1"
            << " published_faces=12 materials=2 per_material_vertices=24 per_material_indices=36"
            << " head_publications=1 suffix_publications=1"
            << " pending_credit_bytes=" << pending_credits - baseline_credits
            << " suffix_credit_bytes=" << suffix_credits - baseline_credits << '\n';
}
#endif

#if defined(SECTION_LIGHT_BINDING_DRIVER)
void
TestDenseCutoutFallback(cutum::GpuGreedyEmitState &state,
                        cutum::UBlockRegistry &registry,
                        const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 coord(0, -3, 0);
  for (int y = 0; y < CHUNK_SIZE; ++y)
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int x = 0; x < CHUNK_SIZE; ++x)
        world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(x, y, z),
                       (x + y + z) % 2 ? kSolidCutout : kTransparentCutout);
  const auto snapshot = ChunkMeshSnapshot::Capture(world, coord, 1);
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  std::vector<GreedyMeshBatch> batches;
  Expect(!TryGpuOpaqueEmitToBatches(state, snapshot, registry, coord, batches,
                                    catalog.get()) &&
             batches.empty(),
         "dense cutout GPU rectangle overflow is rejected without partial "
         "geometry");
  const auto complete =
      UGreedyMesher::BuildChunkMesh(snapshot, registry, catalog.get());
  Expect(complete.size() == CHUNK_VOLUME * 6u,
         "CPU route preserves all 24576 checkerboard cutout faces after "
         "bounded GPU rejection");
  Expect(glGetError() == GL_NO_ERROR,
         "dense cutout rejection does not issue invalid GL operations");

  RelightJobSpec spec;
  spec.min_world_y = world.GetVerticalProfile().MinY;
  spec.max_world_y = world.GetVerticalProfile().MaxY;
  const auto light =
      UChunkRelightSnapshot::CaptureSections(world, spec, {coord})
          .Compute(registry);
  Expect(light.inputs_complete && light.chunks.size() == 1,
         "dense packed recovery has independent physical light inputs");
  world.GetChunkManager().GetChunk(coord)->ReplaceComputedLightVolume(
      *light.chunks[0].padded_light, true, true);
  Expect(world.RecordLightCalculation(light, catalog) == 1,
         "dense recovery installs current physical proof");
  DeferredTestMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  cache.SetMeshRebuildFocus(coord, 4, 1);
  const auto revision = cache.GetChunkMeshRevision(coord);
  const auto *chunk = world.GetChunkManager().GetChunk(coord);
  auto &demand = cache.GetRenderDemandStore();
  demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 1.0,
                    cache.GetCaptureStore().WorldEpoch(),
                    chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(
      coord, cache.GetCaptureStore().WorldEpoch(), chunk->GetIncarnation(),
      chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  const auto current =
      ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, coord);
  Expect(current.certifiedPaddedLight,
         "packed overflow input carries a certified physical volume");
  ChunkMeshCaptureAdmissionTestAccess::QueuePacked(cache, current, registry);
  const auto held_slots = ChunkMeshCaptureAdmissionTestAccess::HoldAllPackedSlots(cache);
  ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
  const bool slot_refusal_retained = held_slots.size() == 2 &&
      cache.GetPendingGpuAppliesCount() == 1 && cache.IsPendingGpuQueued(coord) &&
      cache.IsGpuExtractInFlight(coord) && cache.HasInflightMeshBuild(coord) &&
      cache.GetPublishCount(coord) == 0 &&
      ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 0;
  Expect(slot_refusal_retained,
         "staging slot refusal preserves queued snapshot and exact active owner");
  ChunkMeshCaptureAdmissionTestAccess::ReleaseHeldPackedSlots(cache, held_slots);
  std::cout << "gpu_slot_refusal retained=" << slot_refusal_retained << '\n';

  for (int i = 0; i < 8 && cache.GetPendingGpuAppliesCount(); ++i)
  {
    ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
    glFinish();
  }
  Expect(cache.GetPendingGpuAppliesCount() == 0 && cache.HasPendingDirty(),
         "actual packed overflow terminates with a recovery obligation");
  Expect(
      ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 2,
      "failed actual GPU ticket releases its staging slot even when invalid");
  Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
             cache, world, coord, cache.GetChunkMeshRevision(coord))
             .has_value(),
         "overflow recovery can recapture current authoritative inputs");
  const auto retry =
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
  Expect(retry.Scheduled == 1 &&
             cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
         "overflow retry is submitted to the actual bounded worker queue");
  cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
  std::cout << "packed recovery drawable=" << cache.HasDrawableGreedyMesh(coord)
            << " vertices=" << cache.GetGreedyVertexCount()
            << " dirty=" << cache.HasPendingDirty()
            << " pending=" << cache.GetPendingGpuAppliesCount()
            << " eligibility=" << backend.eligibility_calls << '\n';
  Expect(cache.HasDrawableGreedyMesh(coord) &&
             cache.GetGreedyVertexCount() == CHUNK_VOLUME * 6u * 4u &&
             !cache.HasPendingDirty() &&
             cache.GetPendingGpuAppliesCount() == 0 &&
             backend.eligibility_calls == 0,
         "failed packed section recovers all faces on CPU without GPU retry");
  const auto published = cache.GetPublishCount(coord);
  ChunkMeshCaptureAdmissionTestAccess::QueuePacked(
      cache,
      ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, coord),
      registry);
  for (int i = 0; i < 8 && cache.GetPendingGpuAppliesCount(); ++i)
  {
    ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
    glFinish();
  }
  Expect(cache.GetPendingGpuAppliesCount() == 0 &&
             cache.GetPublishCount(coord) == published &&
             cache.GetGreedyVertexCount() == CHUNK_VOLUME * 6u * 4u &&
             cache.HasDrawableGreedyMesh(coord) && cache.HasPendingDirty() &&
             ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 2,
         "another actual packed overflow retains the complete drawable "
         "predecessor");
  cache.RemoveChunk(coord);
  Expect(!ChunkMeshCaptureAdmissionTestAccess::HasCpuRecovery(cache, coord),
         "eviction clears recovery routing instead of retaining coordinates");
  for (int i = 0; i < UGpuMeshPipeline::kReadbackRing + 4; ++i)
  {
    ChunkMeshCaptureAdmissionTestAccess::QueuePacked(
        cache,
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, coord),
        registry);
    ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
    Expect(cache.GetPendingGpuAppliesCount() == 1 &&
               ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 1,
           "eviction fixture holds a real dispatched staging/readback ticket");
    cache.RemoveChunk(coord);
    Expect(
        cache.GetPendingGpuAppliesCount() == 0 &&
            ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 2,
        "repeated in-flight eviction releases staging and bounded PBO leases");
  }
  glFinish();
  Expect(glGetError() == GL_NO_ERROR,
         "packed overflow and CPU recovery issue no invalid GL operations");
}

void TestGpuPendingByteAdmission(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, bool exact)
{
  using namespace cutum;
  auto &credits = UPipelineAdmission::Get();
  const auto baseline = credits.GpuPendingBytes();
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetBlock({8, 8, 8}, kStone);
  const glm::ivec3 root(0);
  DeferredTestMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  cache.SetMeshRebuildFocus(root, 4, 1);
  using Access = ChunkMeshCaptureAdmissionTestAccess;
  const auto slots = exact ? UGpuMeshPipeline::kDefaultMaxSlots : 2u;
  const auto initial = credits.ReadReservations();
  constexpr auto packet = sizeof(Access::PackedRangePending(cache));
  constexpr auto staging = UGpuMeshSlotAllocator::kBytesPerSlot;
  constexpr auto minimum = packet + staging;
  Access::InitPacked(cache, slots);
  const auto inspect = [&] {
    TerrainGpuBufferCensus census;
    cache.GetGpuMeshPipeline()->InspectGpuBuffers(census);
    const auto snapshot = census.Read();
    const auto &pool = snapshot.roles[static_cast<size_t>(TerrainGpuBufferRole::PackedPool)];
    const auto &reads = snapshot.roles[static_cast<size_t>(TerrainGpuBufferRole::PackedReadback)];
    Expect(snapshot.contextAvailable && !snapshot.failedQueries && !snapshot.overflow &&
               pool.objects == 2 && pool.bytes == slots * (staging + sizeof(DrawIndirectCmd)) &&
               reads.objects == 2 * UGpuMeshPipeline::kReadbackRing &&
               reads.bytes == UGpuMeshPipeline::kReadbackRing * (16 + staging + kGpuRectsSsboBytes),
           "physical GL slot and readback allocations are independent of pending byte charges");
    return std::array<size_t, 2>{pool.bytes, reads.bytes};
  };
  const auto stores = inspect();
  Expect(cache.GetGpuMeshPipeline()->GetAllocator().GetFreeSlotCount() == slots &&
             initial.gpu_pending_limit == 256u * 1024 * 1024 && credits.GpuPendingBytes() == baseline,
         "empty packed store uses no per-packet credits");
  size_t ready_result_bytes = 0;
  cache.MarkDirtyPriority(root);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  const auto revision = cache.GetChunkMeshRevision(root);
  const auto *chunk = world.GetChunkManager().GetChunk(root);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
      0, 1.0, epoch, chunk->GetIncarnation());
  cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
      chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  const auto empty_snapshot_owners = cache.InspectPublicationStorage({});
  size_t ready_snapshot_bytes = 0;
  const auto deliver = [&]() {
    auto input = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
    Expect(ChunkMeshCaptureAdmissionTestAccess::AdmitCpuThenAdvanceReceiptFrame(cache, std::move(input), registry) &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "GPU byte fixture actual worker produces deferred snapshot");
    const auto ready = cache.InspectPublicationStorage({});
    ready_snapshot_bytes = ready.completed_result_backing.requested;
    ready_result_bytes = credits.ResultPendingBytes();
    Expect(ready_result_bytes > initial.result_bytes, "deferred ready result owns result credit");
    Expect(ready.completed_results == 1 && ready.completed_gpu_snapshots == 1 &&
               ready.mesh_tasks.live_allocations == 0 && ready.mesh_tasks.live_bytes == 0 &&
               ready_snapshot_bytes >= sizeof(ChunkMeshSnapshot),
           "the ready GPU result owns its own snapshot after the task allocation retires");
    cache.DrainAsyncMeshResults(world, registry, 1);
  };
  credits.SetGpuCap(exact ? baseline + minimum - 1 : baseline);
  deliver();
  const bool refused = cache.GetPendingGpuAppliesCount() == 0 &&
      cache.IsChunkMeshDirty(root) && !cache.HasInflightMeshBuild(root) &&
      cache.GetChunkMeshRevision(root) == revision && credits.GpuPendingBytes() == baseline;
  Expect(refused, "GPU byte refusal returns exact demand without ghost owner");
  const auto refused_snapshot_owners = cache.InspectPublicationStorage({});
  Expect(refused_snapshot_owners.completed_gpu_snapshots == 0 && refused_snapshot_owners.gpu_pending_snapshots == 0 &&
             refused_snapshot_owners.gpu_pending_host.requested == empty_snapshot_owners.gpu_pending_host.requested,
         "refusing GPU admission leaves no ready snapshot or extra pending backing");
  // Clean the baseline's unexpected acceptance so the negative run is bounded.
  if (cache.GetPendingGpuAppliesCount()) cache.CancelAsyncInFlightKeepDirty();
  Expect(credits.ResultPendingBytes() == initial.result_bytes && inspect() == stores,
         "denial retires the ready result without touching preallocated buffers");
  credits.SetGpuCap(exact ? baseline + minimum : initial.gpu_pending_limit);
  deliver();
  const bool charged = cache.GetPendingGpuAppliesCount() == 1 && credits.GpuPendingBytes() > baseline;
  Expect(charged, "accepted pending GPU payload owns byte credit");
  const auto &pending = Access::PackedRangePending(cache);
  Expect(pending.crossCenters.empty() && pending.resultCredit && pending.resultCredit->Held() &&
             pending.gpuCredit && pending.gpuCredit->Held() &&
             credits.ResultPendingBytes() == ready_result_bytes &&
             credits.GpuPendingBytes() == baseline + minimum && inspect() == stores,
         "one queued stone packet owns staging and transferred result credits exactly once");
  credits.SetGpuCap(initial.gpu_pending_limit);
  const auto pending_snapshot_owners = cache.InspectPublicationStorage({});
  Expect(pending_snapshot_owners.completed_gpu_snapshots == 0 && pending_snapshot_owners.gpu_pending_snapshots == 1 &&
             pending_snapshot_owners.gpu_pending_queue_requested_bytes >= sizeof(ChunkMeshSnapshot) &&
             pending_snapshot_owners.gpu_pending_host.requested > pending_snapshot_owners.gpu_pending_queue_requested_bytes,
         "GPU pending queue blocks own the inline snapshot and the packet's separate allocations");
  for (int n = 0; n < 8 && cache.GetPendingGpuAppliesCount(); ++n)
  {
    ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
    glFinish();
  }
  const bool current = cache.GetGpuMeshPipeline()->HasGpuMesh(root) &&
      cache.IsPublishedMeshCurrentForInputs(root, world) &&
      cache.GetPendingGpuAppliesCount() == 0 && credits.GpuPendingBytes() == baseline;
  Expect(current, "GPU byte successor publishes actual current GPU geometry and releases credit");
  Expect(credits.ResultPendingBytes() == initial.result_bytes && inspect() == stores &&
             cache.GetGpuMeshPipeline()->GetAllocator().GetBoundSlotCount() == 1,
         "published mesh retains a physical slot after result and GPU credits retire");
  std::cout << "gpu_credit_join slots=" << slots << " ring=" << UGpuMeshPipeline::kReadbackRing
            << " packet=" << packet << " staging=" << staging << " minimum=" << minimum
            << " commands=" << sizeof(DrawIndirectCmd) << " rects=" << kGpuRectsSsboBytes
            << " pool=" << stores[0] << " readback=" << stores[1]
            << " exact=" << exact << " retired=1\n";
  const auto retired_snapshot_owners = cache.InspectPublicationStorage({});
  Expect(retired_snapshot_owners.gpu_pending_snapshots == 0 &&
             retired_snapshot_owners.gpu_pending_host.requested == retired_snapshot_owners.gpu_pending_queue_requested_bytes,
         "publication retires queued payloads and leaves only reusable deque backing");
  std::cout << "gpu_byte_admission refused=" << refused << " charged=" << charged
            << " current=" << current << '\n';
  std::cout << "mesh_snapshot_gpu_handoff ready_backing=" << ready_snapshot_bytes
            << " snapshot_bytes=" << sizeof(ChunkMeshSnapshot)
            << " pending_queue=" << pending_snapshot_owners.gpu_pending_queue_requested_bytes
            << " pending_total=" << pending_snapshot_owners.gpu_pending_host.requested
            << " retired_queue=" << retired_snapshot_owners.gpu_pending_queue_requested_bytes << '\n';
}

void TestGpuEnqueueQuotaLifetime(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    const std::string_view repair_probe)
{
  using namespace cutum;
  for (int mode = repair_probe.empty() ? 0 : 2; mode < 3; ++mode)
  {
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetBlock({8, 8, 8}, kStone);
  const glm::ivec3 root(0);
  DeferredTestMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  cache.SetMeshRebuildFocus(root, 4, 1);
  ChunkMeshCaptureAdmissionTestAccess::InitPacked(cache);
  cache.MarkDirtyPriority(root);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  const auto initial_revision = cache.GetChunkMeshRevision(root);
  const auto *chunk = world.GetChunkManager().GetChunk(root);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  cache.GetRenderDemandStore().NoteDemand(root, initial_revision, chunk->GetLightFieldRevision(),
      0, 1.0, epoch, chunk->GetIncarnation());
  cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
      chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  const auto prepare = [&]() {
    flat.FillAllLoadedChunks(world);
    cache.GetRenderDemandStore().NoteDemand(root, cache.GetChunkMeshRevision(root),
        chunk->GetLightFieldRevision(), 0, 1.0, epoch, chunk->GetIncarnation());
    cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
        chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, root,
        cache.GetChunkMeshRevision(root)).has_value(), "quota fixture captures current input");
  };
  const auto schedule = [&]() {
    prepare();
    const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0);
    Expect(tick.Scheduled == 1 && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "quota fixture actual cache worker finishes");
  };
  const auto drain = [&]() {
    cache.DrainAsyncMeshResults(world, registry, 8);
    for (int n = 0; n < 8 && cache.GetPendingGpuAppliesCount(); ++n)
    {
      cache.DrainPendingGpuMeshes(world, registry, 8, 1000);
      glFinish();
    }
  };
  if (mode != 0)
  {
    schedule();
    drain();
    Expect(cache.GetGpuMeshPipeline()->HasGpuMesh(root) &&
               cache.IsPublishedMeshCurrentForInputs(root, world),
           "quota fixture has actual current GPU predecessor");
    world.SetBlock({10, 8, 8}, kStone);
    cache.MarkDirtyPriority(root);
  }
  schedule();
  const auto revision = cache.GetChunkMeshRevision(root);
  const auto predecessor = cache.GetPublishCount(root);
  MeshWorkAdmission zero;
  zero.enqueue_gpu_budget = 0;
  cache.SetMeshWorkAdmission(zero);
  cache.SetEnterLitQuiesce(mode == 2);
  cache.DrainAsyncMeshResults(world, registry, 8);
  const bool retained = mode == 0
      ? cache.GetPendingGpuAppliesCount() == 1
      : cache.GetPendingGpuAppliesCount() == 0 && !cache.HasInflightMeshBuild(root) &&
          cache.GetPublishCount(root) == predecessor &&
          (mode == 2 ? cache.IsRemeshAfterApplyPending(root) : cache.IsChunkMeshDirty(root));
  Expect(retained && cache.GetChunkMeshRevision(root) == revision,
         "zero GPU enqueue quota retains remesh debt and allows FirstMesh");
  cache.SetEnterLitQuiesce(false);
  MeshWorkAdmission positive;
  positive.enqueue_gpu_budget = 8;
  cache.SetMeshWorkAdmission(positive);
  if (mode != 0)
  {
    // Real main tick promotes parked RAA; zero scheduling keeps this boundary observable.
    if (!repair_probe.empty())
    {
      size_t refusals = 0;
      bool threw = false;
      {
        const observation::Scope allocation(0);
        try
        {
          cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
        }
        catch (const std::bad_alloc &)
        {
          threw = true;
        }
        refusals = observation::Snapshot().refusals;
      }
      const bool pending = cache.IsRemeshAfterApplyPending(root);
      const bool dirty = cache.IsChunkMeshDirty(root);
      Expect(refusals > 0 && !dirty && cache.GetPublishCount(root) == predecessor &&
                 cache.GetGpuMeshPipeline()->HasGpuMesh(root),
             "refused repair keeps the previous real packed publication");
      if (repair_probe == "--packed-parked-repair-baseline")
      {
        Expect(threw && !pending, "original sweep loses the parked packed repair");
        std::cout << "packed_parked_repair_original threw=1 pending=0 dirty=0\n";
        return;
      }
      Expect(!threw && pending && cache.GetChunkMeshRevision(root) == revision,
             "refused repair does not consume the parked packed request");
      std::cout << "packed_parked_repair refusals=" << refusals << " retained=1\n";
    }
    cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
    Expect(cache.IsChunkMeshDirty(root), "quota release exposes executable dirty successor");
    schedule();
  }
  drain();
  const bool current = cache.GetGpuMeshPipeline()->HasGpuMesh(root) &&
      cache.IsPublishedMeshCurrentForInputs(root, world) &&
      cache.GetPublishCount(root) == predecessor + 1 &&
      !cache.IsChunkMeshDirty(root) && !cache.IsRemeshAfterApplyPending(root) &&
      cache.GetPendingGpuAppliesCount() == 0;
  Expect(current, "GPU enqueue quota successor publishes current without new dirty ingress");
  std::cout << "gpu_enqueue_quota mode=" << mode << " retained=" << retained
            << " current=" << current << '\n';
  }
}

void TestGpuPendingCancellationLifetime(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  for (int mode = 0; mode < 7; ++mode)
    for (int phase = 0; phase < 3; ++phase)
  {
  const auto baseline = UPipelineAdmission::Get().GpuPendingBytes();
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetBlock({8, 8, 8}, kStone);
  const glm::ivec3 root(0);
  DeferredTestMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  cache.SetMeshRebuildFocus(root, 4, 1);
  ChunkMeshCaptureAdmissionTestAccess::InitPacked(cache);
  cache.MarkDirtyPriority(root);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  const auto initial_revision = cache.GetChunkMeshRevision(root);
  const auto *chunk = world.GetChunkManager().GetChunk(root);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  cache.GetRenderDemandStore().NoteDemand(root, initial_revision, chunk->GetLightFieldRevision(),
      0, 1.0, epoch, chunk->GetIncarnation());
  cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
      chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  const auto prepare = [&]() {
    flat.FillAllLoadedChunks(world);
    const auto current_epoch = cache.GetCaptureStore().WorldEpoch();
    cache.GetRenderDemandStore().NoteDemand(root, cache.GetChunkMeshRevision(root),
        chunk->GetLightFieldRevision(), 0, 1.0, current_epoch, chunk->GetIncarnation());
    cache.GetRenderDemandStore().NoteLightCalculationSettled(root, current_epoch,
        chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, root,
        cache.GetChunkMeshRevision(root)).has_value(), "quota fixture captures current input");
  };
  const auto schedule = [&]() {
    prepare();
    const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0);
    Expect(tick.Scheduled == 1 && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "quota fixture actual cache worker finishes");
  };
  const auto drain = [&]() {
    cache.DrainAsyncMeshResults(world, registry, 8);
    for (int n = 0; n < 8 && cache.GetPendingGpuAppliesCount(); ++n)
    {
      cache.DrainPendingGpuMeshes(world, registry, 8, 1000);
      glFinish();
    }
  };
  schedule();
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(cache.GetPendingGpuAppliesCount() == 1 &&
             UPipelineAdmission::Get().GpuPendingBytes() > baseline,
         "GPU cancellation starts with actual accepted charged pending result");
  if (phase > 0)
  {
    ChunkMeshCaptureAdmissionTestAccess::KickOnly(cache, registry);
    glFinish();
    if (phase == 2)
      Expect(ChunkMeshCaptureAdmissionTestAccess::AdvancePackedToKicked(cache, registry),
             "actual counter completion and emit establish exact Kicked phase");
  }
  const auto revision = cache.GetChunkMeshRevision(root);
  if (mode == 0) cache.CancelAsyncMeshWork();
  if (mode == 1) cache.CancelAsyncInFlightKeepDirty();
  if (mode == 2) cache.RemoveChunk(root);
  if (mode == 3) cache.CancelInFlightOutsideHorizontalRadius({4, 0, 0}, 0, -1);
  if (mode == 4) cache.CancelAsyncInFlightKeepDirty(root, 0);
  if (mode == 5) cache.MarkAllDirty();
  if (mode == 6)
  {
    const auto generation = cache.GetCaptureStore().CapturePolicyGeneration();
    settings.Lighting = LightingMode::Full;
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Full));
    cache.SetPrepareRenderLightFn([](uint64_t, const SectionGeometryRenderInputs &,
                                    const SectionRenderLightSnapshot &)
        -> std::shared_ptr<SectionRenderLightBinding> { return nullptr; });
    cache.SetRenderSettings(settings);
    cache.DrainPendingGpuMeshes(world, registry, 0, 0);
    Expect(cache.GetCaptureStore().LightInputsPolicy() == MeshLightInputs::PhysicalField &&
               cache.GetCaptureStore().CapturePolicyGeneration() != generation &&
               cache.GetCaptureStore().WorldEpoch() == epoch &&
               cache.GetPendingGpuAppliesCount() == 0 &&
               UPipelineAdmission::Get().GpuPendingBytes() == baseline &&
               cache.IsChunkMeshDirty(root),
           "actual policy transition retires pending payload and retains demand");
    settings.Lighting = LightingMode::Flat;
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    cache.SetPrepareRenderLightFn({});
    cache.SetRenderSettings(settings);
    cache.DrainPendingGpuMeshes(world, registry, 0, 0);
    Expect(cache.GetCaptureStore().LightInputsPolicy() == MeshLightInputs::Baked &&
               cache.GetCaptureStore().CapturePolicyGeneration() != generation &&
               cache.GetCaptureStore().WorldEpoch() == epoch,
           "actual policy return cannot reuse old same-mode capture generation");
  }

  const bool protected_job = mode == 4;
  const bool boundary = protected_job
      ? cache.GetPendingGpuAppliesCount() == 1 && cache.HasInflightMeshBuild(root) &&
          UPipelineAdmission::Get().GpuPendingBytes() > baseline
      : cache.GetPendingGpuAppliesCount() == 0 && !cache.HasInflightMeshBuild(root) &&
          !cache.IsGpuExtractInFlight(root) &&
          UPipelineAdmission::Get().GpuPendingBytes() == baseline &&
          cache.IsChunkMeshDirty(root) == (mode == 1 || mode == 6);
  Expect(boundary, "GPU cancellation retires exact pending resource or preserves protected owner");
  if (!protected_job)
  {
    cache.DrainPendingGpuMeshes(world, registry, 8, 1000);
    Expect(cache.GetPublishCount(root) == 0, "cancelled GPU result cannot publish late");
    if (mode != 1 && mode != 6) cache.MarkDirtyPriority(root); // explicit new demand after abandonment
    else Expect(cache.GetChunkMeshRevision(root) == revision,
                "KeepDirty retains original request revision");
    schedule();
  }
  drain();
  const bool current = cache.GetGpuMeshPipeline()->HasGpuMesh(root) &&
      cache.IsPublishedMeshCurrentForInputs(root, world) &&
      cache.GetPendingGpuAppliesCount() == 0 && !cache.IsChunkMeshDirty(root) &&
      !cache.IsRemeshAfterApplyPending(root) &&
      UPipelineAdmission::Get().GpuPendingBytes() == baseline;
  Expect(current, "GPU cancellation current or protected successor publishes and releases bytes");
  std::cout << "gpu_pending_cancel mode=" << mode << " phase=" << phase
            << " boundary=" << boundary << " current=" << current << '\n';
  }
}

void TestPackedLightArtifactOwnership(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 root(0);
  world.SetBlock({14, 4, 14}, kStone);
  DeferredTestMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = false;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  cache.SetMeshRebuildFocus(root, 4, 1);
  cache.MarkDirty(root);
  SectionRenderLightBindings owner;
  bool reject_successor = false;
  cache.SetPrepareRenderLightFn(
      [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
          const SectionRenderLightSnapshot &light)
      {
        return reject_successor ? nullptr
                                : owner.PrepareForWorld(epoch, geometry, light);
      });
  const auto settle = [&]()
  {
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto field =
        UChunkRelightSnapshot::CaptureSections(world, spec, {root})
            .Compute(registry);
    Expect(field.inputs_complete && field.chunks.size() == 1,
           "packed artifact fixture computes complete physical field");
    world.GetChunkManager().ReplaceComputedSectionLightVolume(
        root, *field.chunks[0].padded_light, true, true);
    Expect(world.RecordLightCalculation(
               field, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "packed artifact fixture records canonical physical proof");
    auto &demand = cache.GetRenderDemandStore();
    const auto *chunk = world.GetChunkManager().GetChunk(root);
    demand.NoteDemand(
        root, cache.GetChunkMeshRevision(root), chunk->GetLightFieldRevision(),
        0, 1.0, cache.GetCaptureStore().WorldEpoch(), chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(
        root, cache.GetCaptureStore().WorldEpoch(), chunk->GetIncarnation(),
        chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  };
  const auto flatten = [&]()
  { cache.UpdateVisibleInstances(Frustum{}, glm::mat4(1), glm::vec3(0)); };
  const auto pack = [&]()
  {
    auto snapshot =
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
    ChunkMeshCaptureAdmissionTestAccess::QueuePacked(cache, std::move(snapshot),
                                                     registry);
    for (int n = 0; n < 8 && cache.GetPendingGpuAppliesCount(); ++n)
    {
      ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
      glFinish();
    }
    Expect(cache.GetPendingGpuAppliesCount() == 0,
           "actual packed artifact pipeline completes");
    flatten();
  };
  const auto packed_bytes = [&]()
  {
    const auto &allocator = cache.GetGpuMeshPipeline()->GetAllocator();
    const auto *slot = allocator.GetSlot(root);
    Expect(slot && slot->QuadCount == 6,
           "actual packed artifact contains all six cube faces");
    std::vector<uint8_t> bytes(slot->QuadCount * sizeof(PackedQuad));
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocator.GetQuadSsbo());
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,
                       slot->OffsetQuads * sizeof(PackedQuad),
                       static_cast<GLsizeiptr>(bytes.size()), bytes.data());
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    return bytes;
  };
  settle();
  pack();
  // Published-field admission is mutually exclusive with a geometry owner.
  // Exercise the guard, not an impossible synthetic field/GPU overlap.
  const auto before_conflict = cache.GetPublishCount(root);
  auto older_geometry = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
  ChunkMeshCaptureAdmissionTestAccess::QueuePacked(cache, std::move(older_geometry), registry);
  world.SetBlock({16, 4, 16}, kFire);
  settle();
  const bool excluded = !cache.RequestPublishedLightRefresh(world, registry, root) &&
      !cache.IsPublishedLightRefreshPending(root) && cache.GetPendingGpuAppliesCount() == 1;
  Expect(excluded, "published field owner cannot overlap pending GPU geometry owner");
  for (int n=0;n<8 && cache.GetPendingGpuAppliesCount();++n) {
    ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
    glFinish();
  }
  const bool compatible = cache.IsPublishedMeshCurrentForInputs(root, world) &&
      cache.GetPublishCount(root) == before_conflict + 1 &&
      cache.GetGpuMeshPipeline()->HasGpuMesh(root);
  Expect(compatible, "older physical GPU geometry publishes with current compatible field");
  const auto geometry_publication = cache.GetPublishCount(root);
  const auto geometry_bytes = packed_bytes();
  world.SetBlock({16, 4, 16}, BLOCK_AIR);
  settle();
  Expect(cache.RequestPublishedLightRefresh(world, registry, root),
         "field owner admits after geometry conflict has retired");
  cache.DrainPendingGpuMeshes(world, registry, 8, -1);
  flatten();
  const bool refreshed = !cache.IsPublishedLightRefreshPending(root) &&
      cache.IsPublishedMeshCurrentForInputs(root, world) &&
      cache.GetPublishCount(root) == geometry_publication && packed_bytes() == geometry_bytes &&
      !cache.IsChunkMeshDirty(root) && !cache.IsRemeshAfterApplyPending(root);
  Expect(refreshed, "actual field refresh completes without geometry publication or byte changes");
  ProbeCertifiedBinding(owner, cache.GetPublishedRenderLightBinding(root));
  std::cout << "gpu_field_owner excluded=" << excluded << " compatible=" << compatible
            << " refreshed=" << refreshed << '\n';
  std::cerr << "packed artifact refs=" << cache.GetGpuPackedOpaqueRefs().size()
            << " transparent=" << cache.GetGpuPackedTransparentRefs().size()
            << " resident=" << cache.GetGpuMeshPipeline()->HasGpuMesh(root)
            << " published_binding="
            << bool(cache.GetPublishedRenderLightBinding(root))
            << " dirty=" << cache.HasPendingDirty()
            << " revision=" << cache.GetChunkMeshRevision(root) << '\n';
  Expect(cache.GetGpuPackedOpaqueRefs().size() == 1,
         "actual GPU cube publishes a packed draw reference");
  auto original = cache.GetGpuPackedOpaqueRefs()[0].renderLightBinding;
  Expect(original && original == cache.GetPublishedRenderLightBinding(root),
         "packed draw initially owns its exact physical source");
  const auto original_words = original->ShaderWords();
  const auto original_slot = cache.GetGpuPackedOpaqueRefs()[0].slotIndex;
  const auto original_bytes = packed_bytes();
  const auto original_allocation =
      cache.GetGpuMeshPipeline()->GetAllocator().GetSlot(root)->generation;
  const auto original_publication = cache.GetPublishCount(root);
  cache.SetRepairGuardWorld(&world);
  for (bool emitter_present : {true, false})
  {
    world.SetBlock({16, 4, 16}, emitter_present ? kFire : BLOCK_AIR);
    settle();
    cache.MarkDirtyPriority(root,
                            MeshRevisionBumpReason::PriorityRelitInstallRepair);
    cache.DrainPendingGpuMeshes(world, registry, 8, -1);
    flatten();
    const auto current = world.CaptureRenderLightSnapshot(root);
    Expect(
        current &&
            original->Matches(cache.GetCaptureStore().WorldEpoch(),
                              original->GeometryInputs(), *current) &&
            original->ShaderWords() == original_words &&
            cache.GetPublishedRenderLightBinding(root) == original &&
            cache.GetPublishCount(root) == original_publication &&
            cache.GetGpuPackedOpaqueRefs().size() == 1 &&
            cache.GetGpuPackedOpaqueRefs()[0].slotIndex == original_slot &&
            cache.GetGpuMeshPipeline()
                    ->GetAllocator()
                    .GetSlot(root)
                    ->generation == original_allocation &&
            packed_bytes() == original_bytes &&
            cache.GetMeshedLightRevision(root) ==
                world.GetChunkManager().GetChunk(root)->GetLightFieldRevision(),
        "actual packed world/cache light update preserves SSBO bytes "
        "allocation and publication");
    ProbeCertifiedBinding(owner, original);
  }
  std::weak_ptr<SectionRenderLightBinding> weak_original = original;
  world.SetBlock({14, 4, 14}, BLOCK_AIR);
  world.SetBlock({13, 4, 14}, kStone);
  for (int x = -16; x < 32; ++x)
    for (int z = -16; z < 32; ++z)
      world.SetBlock({x, 31, z}, kStone);
  cache.MarkDirty(root);
  cache.GetCaptureStore().Invalidate(root);
  settle();
  reject_successor = true;
  cache.RebuildChunkImmediate(world, registry, root);
  flatten();
  Expect(cache.GetPublishedRenderLightBinding(root) == original &&
             cache.GetGeometryAwaitingLightCount() == 1 &&
             cache.GetPublishCount(root) == original_publication,
         "actual resource refusal retains packed predecessor and completed CPU "
         "geometry");
  Expect(cache.GetGpuPackedOpaqueRefs().size() == 1 &&
             cache.GetGpuPackedOpaqueRefs()[0].slotIndex == original_slot &&
             packed_bytes() == original_bytes,
         "resource refusal retains the actual complete previous packed slot");
  Expect(cache.GetGpuPackedOpaqueRefs()[0].renderLightBinding == original &&
             original->ShaderWords() == original_words && original->IsLive(),
         "retained packed draw keeps its own field rather than CPU successor "
         "field");
  std::unordered_set<const SectionLightVolume *> current_volumes;
  world.InspectRetainedRelightStorage(&current_volumes);
  const auto overlap = cache.InspectPublicationStorage(current_volumes);
  Expect(overlap.prior_with_awaiting == 1 && overlap.packed_prior_with_awaiting == 1 &&
             overlap.awaiting == 1 && overlap.awaiting_packed_slots == 0 &&
             overlap.light_references > overlap.distinct_lights &&
             overlap.distinct_lights > overlap.world_shared_lights &&
             !current_volumes.count(original->LightSnapshot().Volume().get()),
         "storage observes the packed predecessor, waiting CPU mesh and distinct old light");
  if (overlap.light_outside_world.supported)
    Expect(overlap.published_cpu.requested > 0 && overlap.awaiting_cpu.requested > 0 &&
               overlap.light_outside_world.requested > 0,
           "old light and both CPU backing groups contribute storage");
  original.reset();
  Expect(!weak_original.expired(),
         "live packed slot retains previous physical lease");
  reject_successor = false;
  cache.DrainPendingGpuMeshes(world, registry, 8, -1);
  flatten();
  const auto successor = cache.GetPublishedRenderLightBinding(root);
  Expect(successor && cache.GetGpuPackedOpaqueRefs().empty() &&
             !cache.GetGpuMeshPipeline()->HasGpuMesh(root) &&
             weak_original.expired() &&
             cache.GetGeometryAwaitingLightCount() == 0 &&
             cache.GetPublishCount(root) == original_publication + 1,
         "ready zero-field CPU geometry retires packed predecessor without "
         "another build");
  const auto retired_overlap = cache.InspectPublicationStorage(current_volumes);
  Expect(retired_overlap.prior_with_awaiting == 0 &&
             retired_overlap.packed_prior_with_awaiting == 0 &&
             retired_overlap.awaiting == 0 &&
             retired_overlap.distinct_lights == retired_overlap.world_shared_lights,
         "publication retirement leaves only the current world volume");
  std::cout << "mesh_publication_storage overlap=" << overlap.prior_with_awaiting
            << " published_cpu=" << overlap.published_cpu.requested
            << " awaiting_cpu=" << overlap.awaiting_cpu.requested
            << " prior_light=" << overlap.light_outside_world.requested
            << " retired_prior_light=" << retired_overlap.light_outside_world.requested << '\n';
  for (int x = -16; x < 32; ++x)
    for (int z = -16; z < 32; ++z)
      world.SetBlock({x, 31, z}, BLOCK_AIR);
  cache.MarkDirty(root);
  cache.GetCaptureStore().Invalidate(root);
  settle();
  cache.RebuildChunkImmediate(world, registry, root);
  flatten();
  Expect(
      cache.GetGpuPackedOpaqueRefs().empty() &&
          !cache.GetGpuMeshPipeline()->HasGpuMesh(root) &&
          weak_original.expired(),
      "visible lit CPU replacement retires packed slot and its source lease");
  pack();
  Expect(cache.GetGpuPackedOpaqueRefs().size() == 1 &&
             cache.GetGpuPackedOpaqueRefs()[0].renderLightBinding ==
                 cache.GetPublishedRenderLightBinding(root),
         "later actual packed publication binds its own successor field");
  auto final_binding = cache.GetGpuPackedOpaqueRefs()[0].renderLightBinding;
  std::weak_ptr<SectionRenderLightBinding> weak_final = final_binding;
  final_binding.reset();
  world.SetBlock({13, 4, 14}, BLOCK_AIR);
  cache.MarkDirty(root);
  cache.GetCaptureStore().Invalidate(root);
  pack();
  Expect(cache.GetGpuPackedOpaqueRefs().empty() &&
             !cache.GetGpuMeshPipeline()->HasGpuMesh(root) &&
             weak_final.expired() &&
             ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 2,
         "actual zero-quad packed successor releases slot and physical field "
         "lease");
  Expect(glGetError() == GL_NO_ERROR,
         "packed artifact ownership fixture has no GL errors");
}
#endif

} // namespace decor_mesh_test
