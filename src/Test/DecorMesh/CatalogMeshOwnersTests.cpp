#include "Test/DecorMesh/DecorMeshTestCommon.h"

using namespace decor_mesh_test;

#include "Test/CatalogMeshQueueOwners.h"
#include "Test/RunningMeshCatalogJoinFixture.h"
#include "Test/RunningMeshRenderLightCatalogFixture.h"

namespace decor_mesh_test
{

void TestCatalogPublicationRoots(const char *report_path,bool gpu)
{
  using namespace cutum;using Json=nlohmann::json;
  using Proof=SectionNoSurfaceProof;
  static_assert(sizeof(Proof)==sizeof(SectionGeometryRenderInputs));
  const auto baseline=Proof::Owners();
  Expect(baseline.Current() && !baseline.slots,"clean proof ownership baseline");
  struct Epoch {
    UBlockWorld world;UChunkMeshCache cache;SectionRenderLightBindings resources;
    std::unique_ptr<MeshBuildResult> returned;
    std::shared_ptr<const SectionNoSurfaceProof> no_surface;
    std::weak_ptr<const BlockDefinitionCatalog> old;
  } first,second;
  auto definitions=MakeDefinitions();UBlockRegistry registry(nullptr,definitions);
  const auto publish=[&](char tag){
    auto catalog=definitions->GetCatalogSnapshot();auto by_id=catalog->ById;auto names=catalog->NameToId;
    by_id.at(kStone).DisplayName=std::string(32768,tag);
    definitions->ReplaceAll(std::move(by_id),std::move(names));
  };
  const auto build=[&](Epoch &epoch,char tag){
    publish(tag);epoch.old=definitions->GetCatalogSnapshot();
    auto &world=epoch.world;auto &cache=epoch.cache;
    world.SetFluidDefinitions(definitions.get());world.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
    const glm::ivec3 root(0);world.SetBlock({4,4,4},kStone);
    RelightJobSpec spec;spec.min_world_y=world.GetVerticalProfile().MinY;spec.max_world_y=world.GetVerticalProfile().MaxY;
    auto result=UChunkRelightSnapshot::CaptureSections(world,spec,{root}).Compute(registry);
    Expect(result.inputs_complete && result.chunks.size()==1 && result.content_certificate,"catalog roots use real solver-created certificate");
    world.GetChunkManager().GetChunk(root)->ReplaceComputedLightVolume(*result.chunks[0].padded_light,true,true);
    Expect(world.RecordLightCalculation(result,definitions->GetCatalogSnapshot())==1,"catalog roots install real two-domain field proof");
    auto source=world.CaptureRenderLightSnapshot(root);Expect(bool(source),"catalog roots capture real certified field");
    if(gpu)Expect(epoch.resources.BeginWorld(cache.GetCaptureStore().WorldEpoch(),source->GeometryInputs().world_geometry_identity,16,8u*SectionLightVolume::CellCount,8),"catalog roots initialize real GL binding store");
    cache.SetPrepareRenderLightFn([&epoch,gpu](uint64_t version,const SectionGeometryRenderInputs &geometry,const SectionRenderLightSnapshot &light)->std::shared_ptr<SectionRenderLightBinding>{
      if(gpu)return epoch.resources.Prepare(version,geometry,light);
      return std::make_shared<TestRenderLightBinding>(version,geometry,light);
    });
    auto settings=MakeFrustumMeshSettings();settings.AsyncMeshing=false;settings.FrustumCulling=false;cache.SetRenderSettings(settings);
    cache.RebuildChunkImmediate(world,registry,root);
    auto geometry=cache.GetPublishedGeometryRenderInputs(root);auto binding=cache.GetPublishedRenderLightBinding(root);
    Expect(geometry && geometry->catalog==definitions->GetCatalogSnapshot() && binding && binding->IsLive(),"real CPU mesh publication retains catalog in geometry and field binding");
#if defined(SECTION_LIGHT_BINDING_DRIVER)
    if(gpu)ProbeCertifiedBinding(epoch.resources,binding);
#endif
    auto snapshot=ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache,world,root);
    UAsyncMeshBuilder builder(1);Expect(builder.Enqueue(snapshot,registry) && builder.WaitIdleFor(std::chrono::seconds(10)),"actual worker returns catalog-bearing mesh result");
    auto completed=builder.DrainCompleted(1);Expect(completed.size()==1 && completed[0].InputCatalog,"returned mesh result owns immutable input catalog");
    epoch.returned=std::make_unique<MeshBuildResult>(std::move(completed[0]));
    auto stored=cache.GetCaptureStore().CaptureAndStore(world,root,cache.GetChunkMeshRevision(root));
    Expect(bool(stored),"actual capture cache owns its snapshot");
    world.GetChunkManager().EnsureChunk({2,0,0});
    auto proof=UGreedyMesher::CaptureNoSurface(world,{2,0,0},registry,definitions->GetCatalogSnapshot());
    Expect(bool(proof),"actual mesher creates no-surface proof with owned geometry catalog");
    epoch.no_surface=std::make_shared<SectionNoSurfaceProof>(std::move(*proof));
  };
  build(first,'a');build(second,'b');publish('c');UBlockDefinitionStorage::ReleaseThreadReads();
  auto current=definitions->GetCatalogSnapshot();
  Expect(!first.old.expired() && !second.old.expired(),"distinct old payloads remain after actual current publication replacement");
  const auto visit=[&](CatalogPublicationRootInspector &out,Epoch &epoch){epoch.world.InspectCatalogRoots(out);epoch.cache.InspectCatalogRoots(out);out.MeshResult(*epoch.returned);out.NoSurface(epoch.no_surface);};
  CatalogPublicationRootInspector observer;observer.BlockCatalog(current);visit(observer,first);visit(observer,second);
  CatalogRuntimeDomain joined_resources;joined_resources.BlockStorage(definitions);joined_resources.BlockCatalog(current);
  visit(joined_resources,first);visit(joined_resources,second);
  const auto joined_bytes=joined_resources.Catalogs().known_storage_bytes;
  for(int i=0;i<64;++i){joined_resources.BlockStorage(definitions);visit(joined_resources,second);visit(joined_resources,first);}
  Expect(joined_resources.Supported() && joined_resources.Catalogs().Objects(CatalogObjectKind::Blocks)==3 &&
      joined_resources.Catalogs().Objects(CatalogObjectKind::BlockStorage)==1 && joined_resources.Catalogs().known_storage_bytes==joined_bytes,
      "one resource/publication identity set joins current storage with two real old field/mesh/returned catalogs and64 aliases");
  const auto union_census=observer.Catalogs();
  Expect(union_census.Objects(CatalogObjectKind::Blocks)==3 && union_census.text_bytes>=3*32769 && !union_census.overflow,"publication graph finds current plus two independent old catalog payloads and authored name capacities");
  Expect(observer.Counts.Nodes(CatalogPublicationRootInspector::Node::Certificate)==2 && observer.Counts.Nodes(CatalogPublicationRootInspector::Node::Binding)==2 && observer.Counts.Nodes(CatalogPublicationRootInspector::Node::Mesh)==2,"real result/certificate/binding nodes counted once");
  Expect(observer.Counts.Nodes(CatalogPublicationRootInspector::Node::NoSurface)==2,"both returned mesher-created proof catalog owners included");
  CatalogPublicationRootInspector fields,caches,omitted,aliases;
  fields.BlockCatalog(current);first.world.InspectCatalogRoots(fields);second.world.InspectCatalogRoots(fields);
  caches.BlockCatalog(current);first.cache.InspectCatalogRoots(caches);second.cache.InspectCatalogRoots(caches);
  omitted.BlockCatalog(current);
  Expect(fields.Catalogs().Objects(CatalogObjectKind::Blocks)==3 && caches.Catalogs().Objects(CatalogObjectKind::Blocks)==3 && omitted.Catalogs().Objects(CatalogObjectKind::Blocks)==1,"field and published mesh owners independently retain both old versions;omitted-root control misses them");
  for(int i=0;i<64;++i){visit(aliases,second);aliases.BlockCatalog(current);visit(aliases,first);}
  Expect(aliases.Catalogs().known_storage_bytes==union_census.known_storage_bytes && aliases.Catalogs().shared_owners==union_census.shared_owners && aliases.Catalogs().objects==union_census.objects,"64 alias/permuted root traversals deduplicate all catalog payloads and controls");
  auto escaped_field=first.world.GetChunkManager().GetSectionLightField({0,0,0});
  auto escaped_context=first.world.GetRecordedLightInputContext({0,0,0},LightDomain::Sky);
  auto escaped_binding=first.cache.GetPublishedRenderLightBinding({0,0,0});
  SectionGeometryRenderInputs invalid;invalid.catalog=escaped_context->input_catalog;
  CatalogMeshSources sources;
  sources.Geometry(invalid);
  sources.Cache(first.cache);
  sources.Cache(second.cache);
  sources.Cache(first.cache);
  Expect(sources.ExtraProofs()==2,"returned mesher proofs counted without manual registration");
  const auto limits=UPipelineAdmission::Get().ReadReservations();
  CatalogOwnerSourceDomain domain;
  Expect(sources.Bind(domain,limits) && sources.caches==2 && sources.captures==2 &&
         sources.geometry==3 && sources.cache_leases==2 && domain.no_surface_proofs==2 &&
         domain.awaiting_results==64 && CatalogMeshSources::AwaitingBytes==32u*1024u*1024u &&
         domain.capture_snapshots==1024 && domain.pending_gpu==limits.gpu_pending_limit/CatalogMeshSources::PacketMinimum,
         "two cache bounds share one GPU budget and include invalid geometry and returned proofs");
  auto denied=limits;
  denied.gpu_pending_limit=0;
  denied.gpu_pending_bytes=1;
  CatalogMeshSources overflow;
  overflow.geometry=SIZE_MAX;
  overflow.memo_inputs=1;
  Expect(!sources.Bind(domain,denied) && !overflow.Bind(domain,limits) &&
         domain.capture_snapshots==1024,"over-cap and overflowing projections cannot replace the prior domain");
  CatalogPublicationRootInspector invalid_observer;invalid_observer.Geometry(invalid);
  Expect(!invalid.valid && invalid_observer.Catalogs().Objects(CatalogObjectKind::Blocks)==1,"invalid geometry still has an owning catalog slot");invalid={};
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  GreedyGpuPassCache greedy_metadata;CrossGpuPassCache cross_metadata;
  greedy_metadata.batches.resize(1);cross_metadata.batches.resize(1);
  greedy_metadata.batches[0].renderLightBinding=second.cache.GetPublishedRenderLightBinding({0,0,0});
  cross_metadata.batches[0].lightRanges.push_back({0,1,greedy_metadata.batches[0].renderLightBinding});
  sources.BackendRoots(greedy_metadata);
  sources.BackendRoots(cross_metadata);
  CatalogMeshSources reversed;
  reversed.BackendRoots(cross_metadata);
  reversed.BackendRoots(greedy_metadata);
  reversed.Cache(second.cache);
  Expect(sources.Bind(domain,limits) && domain.binding_leases==2 && !domain.backend_leases &&
         reversed.valid && reversed.cache_leases==1 && !reversed.backend_leases,
         "Greedy and Cross metadata aliases are independent of traversal order");
  CatalogPublicationRootInspector metadata;greedy_metadata.InspectCatalogRoots(metadata);cross_metadata.InspectCatalogRoots(metadata);
  Expect(metadata.Catalogs().Objects(CatalogObjectKind::Blocks)==1,"actual backend metadata types deduplicate shared binding catalog");
#endif
  {
    auto alias=first.no_surface;
    Expect(sources.ExtraProofs()==2,"shared aliases do not copy geometry");
    CatalogMeshSources installed;
    installed.NoSurface(alias);
    installed.NoSurface(first.no_surface);
    Expect(installed.proofs==1 && installed.ExtraProofs()==1,"installed alias subtracted once");
    installed.memo_proofs=2;
    Expect(!installed.Bind(domain,limits),"impossible covered count rejects");
    struct Unwind {};
    try
    {
      Proof copy=*alias;
      Proof moved=std::move(copy);
      Expect(Proof::Owners().slots==3,"move transfers a single owning proof");
      copy=*second.no_surface;
      Expect(Proof::Owners().slots==4,"copy assignment into moved-from proof");
      moved=std::move(copy);
      Expect(Proof::Owners().slots==3,"move assignment retires prior proof");
      moved=*alias;
      Expect(Proof::Owners().slots==3,"copy replacement preserves live count");
      throw Unwind{};
    }
    catch (const Unwind &) {}
    Expect(Proof::Owners().slots==2 && !sources.Bind(domain,limits) &&
           domain.no_surface_proofs==2,"same count after unwind requires a new projection");
  }
  std::function<size_t()> callback=[proof=*first.no_surface]{
    CatalogPublicationRootInspector held;
    proof.InspectCatalogRoots(held);
    return held.Counts.catalog_handles;
  };
  CatalogMeshSources callback_sources;
  CatalogOwnerSourceDomain callback_domain;
  Expect(callback_sources.Bind(callback_domain,limits) && callback_domain.no_surface_proofs==3 &&
         callback()==1,"callback owns an independent by-value proof");
  for(auto *epoch:{&first,&second}){epoch->cache.RemoveChunk({0,0,0});epoch->cache.GetCaptureStore().InvalidateAll();epoch->returned.reset();epoch->no_surface.reset();epoch->world.Clear();epoch->resources.Reset();}
  UBlockDefinitionStorage::ReleaseThreadReads();
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  Expect(!second.old.expired(),"backend metadata retains catalog after source cache removal and resource reset");
  CatalogMeshSources after_reset;
  after_reset.BackendRoots(greedy_metadata);
  after_reset.BackendRoots(cross_metadata);
  Expect(after_reset.valid && after_reset.references==2 && after_reset.backend_leases==1,
         "backend still owns one lease after reset");
  greedy_metadata.batches.clear();Expect(!second.old.expired(),"cross metadata independently owns invalid or CPU lease");
  cross_metadata.batches.clear();
#endif
  Expect(second.old.expired() && !first.old.expired(),"collectors retain no strong payload after real owner removal;escaped first roots remain");
  const auto detached=Proof::Owners();
  Expect(detached.slots==1 && callback()==1 && !callback_sources.ExtraProofs(),
         "callback proof remains after both publication owners retire");
  std::thread retire_proof([held=std::move(callback)]() mutable {held={};});
  retire_proof.join();
  const auto retired=Proof::Owners();
  Expect(retired.Current() && retired.slots==baseline.slots && !detached.Current(),
         "final callback release restores baseline");
  CatalogPublicationRootInspector escaped;escaped.LightField(escaped_field);escaped.RelightResult(escaped_context);escaped.Binding(escaped_binding);
  Expect(escaped.Catalogs().Objects(CatalogObjectKind::Blocks)==1,"escaped field/context/binding join one old catalog");
  if(gpu)Expect(!escaped_binding->IsLive(),"reset real GL binding remains an owning CPU object");
  escaped_binding.reset();escaped_field.reset();
  std::thread final_owner([context=std::move(escaped_context)]()mutable{context.reset();});final_owner.join();
  Expect(first.old.expired(),"last cross-thread explicit input context retires old payload despite live weak-only inspectors");
  CatalogPublicationRootInspector final_graph;final_graph.BlockCatalog(current);first.world.InspectCatalogRoots(final_graph);first.cache.InspectCatalogRoots(final_graph);second.world.InspectCatalogRoots(final_graph);second.cache.InspectCatalogRoots(final_graph);
  Expect(final_graph.Catalogs().Objects(CatalogObjectKind::Blocks)==1,"cleared production graph has only current catalog");
  Json report={{"schema","catalog-publication-root-graph.v2"},{"status","PASS"},{"real_GL",gpu},{"old_distinct_versions",2},{"union_catalogs",3},{"union_known_catalog_bytes",union_census.known_storage_bytes},{"omitted_root_catalogs",1},{"certificate_nodes",observer.Counts.Nodes(CatalogPublicationRootInspector::Node::Certificate)},{"binding_nodes",observer.Counts.Nodes(CatalogPublicationRootInspector::Node::Binding)},{"no_surface_proof_nodes",observer.Counts.Nodes(CatalogPublicationRootInspector::Node::NoSurface)},{"result_nodes",observer.Counts.Nodes(CatalogPublicationRootInspector::Node::Relight)},{"field_nodes",observer.Counts.Nodes(CatalogPublicationRootInspector::Node::Field)},{"catalog_reference_visits",observer.Counts.catalog_handles},{"alias64_payload_deduplicated",true},{"invalid_owning_geometry_counted",true},{"observer_does_not_retain_payload",true},{"last_cross_thread_payloads",0},{"final_catalogs",1},{"real_GL_readbacks",gpu?2:0}};
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  report["backend_metadata_lease_roots"]={{"greedy_and_cross_catalogs",1},{"source_owner_removal_retains",true},{"last_metadata_release_retires",true},{"scope","Actual metadata types and CPU/GL binding leases;metadata populated directly,no GPU upload transaction acceptance"}};
#endif
  report["unified_resource_publication"]={{"catalogs",3},{"storage_objects",1},{"known_bytes",joined_bytes},{"alias64_deduplicated",true},{"weak_observer_final_retirement",true}};
  report["proof_lifetime"]={{"baseline",baseline.slots},{"returned",sources.proof_owners.slots},
      {"callback",callback_domain.no_surface_proofs},{"detached",detached.slots},
      {"retired",retired.slots},{"revision",retired.revision},{"bytes",sizeof(Proof)}};
  report["mesh_sources"]={{"caches",sources.caches},{"captures",sources.captures},
      {"geometry",sources.geometry},{"leases",domain.binding_leases},{"proofs",domain.no_surface_proofs},
      {"awaiting_max",domain.awaiting_results},{"capture_max",domain.capture_snapshots},
      {"gpu_max",domain.pending_gpu},{"gpu_limit",limits.gpu_pending_limit},
      {"gpu_minimum",CatalogMeshSources::PacketMinimum}};
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  report["mesh_sources"]["reset_leases"]=after_reset.backend_leases;
#endif
  std::ofstream output(report_path);output<<report.dump(2)<<'\n';Expect(bool(output),"catalog root report writes");std::cout<<report.dump()<<'\n';
}

#if defined(SECTION_LIGHT_BINDING_DRIVER)
void TestTerrainGpuBuffers(const char *path)
{
  using namespace cutum;
  using Role = TerrainGpuBufferRole;
  const auto size = [](const TerrainGpuBufferSnapshot &snapshot, Role role) -> const TerrainGpuBufferSize & {
    return snapshot.roles[static_cast<std::size_t>(role)];
  };
  UGreedyGpuBackend greedy;
  GreedyGpuPassCache greedyPass;
  GreedyMeshBatch triangle;
  triangle.blockId = kStone;
  triangle.vertices.resize(3);
  triangle.indices = {0, 1, 2};
  greedy.RefreshPass(greedyPass, {triangle, triangle}, 1, 1, 1);
  Expect(greedyPass.batches.size() == 2 && greedyPass.batches[0].pooled && greedyPass.batches[1].pooled &&
             greedyPass.batches[0].vbo == greedyPass.batches[1].vbo &&
             greedyPass.batches[0].ebo == greedyPass.batches[1].ebo,
         "two real Greedy batches alias the same vertex and index arena");

  UGpuMeshPipeline packed;
  Expect(packed.Init(2), "create packed slot and readback buffers with the real GL driver");
  std::optional<UMdiVertexPoolStore> mdi(std::in_place);
  constexpr size_t mappedBytes = 144;
  const MeshGpuBucketHandle bucket{1, true};
  auto *mapped = mdi->MapBucket(bucket, mappedBytes);
  Expect(mapped != nullptr, "obtain the MDI transfer backing");
  std::memset(mapped, 0x2c, mappedBytes);
  mdi->UnmapBucket(bucket);
  mdi->FlipBucketOwnership(bucket);

  UCrossGpuBackend cross;
  CrossGpuPassCache crossPass;
  CrossInstanceBatch grass;
  grass.blockId = kTallGrass;
  grass.instances.resize(1);
  grass.instances.front().center = {4.f, 2.f, 1.f};
  Expect(cross.RefreshPass(crossPass, {grass}, 1, 1, 1, 1), "publish the predecessor Cross buffer");
  const auto oldCross = crossPass.batches.front().instanceVbo;
  const auto oldCrossCapacity = crossPass.batches.front().instanceCapacityBytes;
  const auto sample = [&] {
    TerrainGpuBufferCensus census;
    greedyPass.InspectGpuBuffers(census);
    cross.InspectGpuBuffers(crossPass, census);
    packed.InspectGpuBuffers(census);
    if (mdi)
      mdi->InspectGpuBuffers(census);
    return census.Read();
  };

  constexpr size_t bytesPerRow = sizeof(SectionLightDrawTable::Words);
  Expect(greedyPass.LightDrawTable.Prepare({{1, 2, 3, 4}}), "publish the first light draw table");
  const auto previousRows = greedyPass.LightDrawTable.Buffer();
  const auto first = sample();
  Expect(first.contextAvailable && !first.failedQueries && size(first, Role::CrossStaging).objects == 0 &&
             size(first, Role::LightRowsAlternate).objects == 0,
         "observe the first set of GPU stores before any predecessor is held");

  GLuint copy{};
  glGenBuffers(1, &copy);
  glBindBuffer(GL_COPY_WRITE_BUFFER, copy);
  glBufferData(GL_COPY_WRITE_BUFFER, sizeof(glm::vec3), nullptr, GL_STREAM_READ);
  glBindBuffer(GL_COPY_READ_BUFFER, oldCross);
  glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, sizeof(glm::vec3));
  greedyPass.LightDrawTable.SignalDrawComplete();
  const auto instance = grass.instances.front();
  grass.instances.resize(32, instance);
  Expect(cross.RefreshPass(crossPass, {grass}, 2, 2, 2, 2), "publish a Cross successor while preserving predecessor storage");
  Expect(greedyPass.LightDrawTable.Prepare({{4, 3, 2, 1}, {1, 2, 3, 4}}),
         "publish light rows into the alternate physical buffer");
  const auto held = sample();
  GLint readBinding{}, writeBinding{};
  glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &readBinding);
  glGetIntegerv(GL_COPY_WRITE_BUFFER_BINDING, &writeBinding);
  glm::vec3 predecessor{};
  glGetBufferSubData(GL_COPY_WRITE_BUFFER, 0, sizeof(predecessor), &predecessor);
  Expect(static_cast<GLuint>(readBinding) == oldCross && static_cast<GLuint>(writeBinding) == copy &&
             predecessor == glm::vec3(4.f, 2.f, 1.f),
         "the observer preserves both copy targets and an already-submitted predecessor read");
  const auto expectedPacked = 2 * (UGpuMeshSlotAllocator::kBytesPerSlot + sizeof(DrawIndirectCmd));
  const auto expectedReadback = UGpuMeshPipeline::kReadbackRing *
      (16 + UGpuMeshSlotAllocator::kBytesPerSlot + kGpuRectsSsboBytes);
  const auto newCross = crossPass.batches.front().instanceVbo;
  const auto newRows = greedyPass.LightDrawTable.Buffer();
  Expect(held.contextAvailable && !held.failedQueries && !held.overflow &&
             size(held, Role::GreedyPool).objects == 2 &&
             size(held, Role::GreedyPool).bytes == greedyPass.VertexPool.CapacityBytes() &&
             size(held, Role::GreedyBatch).objects == 0 &&
             size(held, Role::CrossCurrent).objects == 1 && size(held, Role::CrossStaging).objects == 1 &&
             size(held, Role::CrossCurrent).bytes == crossPass.batches.front().instanceCapacityBytes &&
             size(held, Role::CrossStaging).bytes == oldCrossCapacity && newCross != oldCross &&
             size(held, Role::LightRowsCurrent).bytes == 2 * bytesPerRow &&
             size(held, Role::LightRowsAlternate).bytes == bytesPerRow && newRows != previousRows &&
             size(held, Role::PackedPool).bytes == expectedPacked && size(held, Role::PackedReadback).bytes == expectedReadback &&
             size(held, Role::MdiScratch).bytes == mappedBytes,
         "measure distinct Greedy, Cross, light-row, packed-slot, readback and MDI backing from the driver");

  TerrainGpuBufferCensus alias;
  alias.Add(Role::CrossStaging, oldCross);
  alias.Add(Role::CrossStaging, oldCross);
  alias.Add(Role::CrossCurrent, oldCross);
  glBindBuffer(GL_TEXTURE_2D, 0);
  const auto aliased = alias.Read();
  Expect(aliased.total.objects == 1 && aliased.total.bytes == oldCrossCapacity && aliased.references == 3 &&
             aliased.sharedAcrossRoles == 1 && glGetError() == GL_INVALID_ENUM,
         "deduplicate equal GL names across routes without consuming an existing GL error");
  glBindBuffer(GL_COPY_READ_BUFFER, 0);
  glDeleteBuffers(1, &copy);
  const auto packedName = packed.GetAllocator().GetQuadSsbo();
  const auto poolName = greedyPass.VertexPool.VertexBuffer();
  bool wrongContextPreserved = false;
#ifdef _WIN32
  auto *owner = glfwGetCurrentContext();
  glfwMakeContextCurrent(nullptr);
  packed.Shutdown();
  wrongContextPreserved = packed.IsReady();
  glfwMakeContextCurrent(owner);
  Expect(wrongContextPreserved && glIsBuffer(packedName),
         "packed shutdown with no current context preserves the active owner");
#endif
  cross.DestroyAll(crossPass);
  greedy.DestroyPass(greedyPass);
  packed.Shutdown();
  mdi.reset();
  const auto retired = sample();
  const auto stale = alias.Read();
  Expect(retired.contextAvailable && !retired.references && !retired.total.objects && !retired.total.bytes &&
             stale.namesWithoutObject == 1 && stale.total.objects == 0 &&
             !glIsBuffer(oldCross) && !glIsBuffer(newCross) && !glIsBuffer(previousRows) &&
             !glIsBuffer(newRows) && !glIsBuffer(packedName) && !glIsBuffer(poolName) && glGetError() == GL_NO_ERROR,
         "release the actual store owners and never recreate a deleted name during observation");
  GLuint destructorBuffer{};
  {
    UGpuMeshPipeline shortLived;
    Expect(shortLived.Init(2), "initialize a second packed owner after shutdown");
    destructorBuffer = shortLived.GetAllocator().GetQuadSsbo();
    Expect(glIsBuffer(destructorBuffer), "a scoped packed owner holds real GL backing");
  }
  Expect(!glIsBuffer(destructorBuffer) && glGetError() == GL_NO_ERROR,
         "a packed owner releases GL storage on destruction in its owning context");

  const auto checkPassBudgets = [&](IUMeshGpuStore &store) {
    constexpr size_t mib = 1024 * 1024;
    auto &tuning = URuntimeTuning::Get();
    const int oldReserve = tuning.GpuVertexPoolReserveMb;
    const int oldLimit = tuning.GpuVertexPoolMaxMb;
    tuning.GpuVertexPoolReserveMb = 2;
    UChunkMeshCache mesh;
    GreedyGpuPassCache opaque, cutout, transparent;
    opaque.passId = GreedyGpuPassId::Opaque;
    cutout.passId = GreedyGpuPassId::Cutout;
    transparent.passId = GreedyGpuPassId::Transparent;
    const auto observe = [&] {
      TerrainGpuBufferCensus census;
      opaque.InspectGpuBuffers(census);
      cutout.InspectGpuBuffers(census);
      transparent.InspectGpuBuffers(census);
      return census.Read();
    };
    nlohmann::json rows = nlohmann::json::array();
    uint64_t revision = 0;
    for (int limit : {3, 1, 0})
    {
      tuning.GpuVertexPoolMaxMb = limit;
      ++revision;
      for (auto *pass : {&opaque, &transparent})
      {
        store.RefreshPassRefs(*pass, mesh, {}, revision, revision, revision, false);
        auto &pool = pass->VertexPool;
        Expect(pool.GetMaxCapacityBytes() == limit * mib && pool.CapacityBytes() == 2 * mib,
               "refresh applies per-pass cap without shrinking existing stores");
        if (limit == 1)
          Expect(!pool.EnsureMinCapacity(2 * mib, mib), "lowered cap rejects growth");
      }
      const auto now = observe();
      const auto &stores = size(now, Role::GreedyPool);
      Expect(now.contextAvailable && !now.failedQueries && !now.overflow &&
                 !cutout.VertexPool.CapacityBytes() && stores.objects == 4 && stores.bytes == 4 * mib,
             "opaque and transparent own separate pairs of GL stores");
      rows.push_back({{"cap_bytes_per_pool", opaque.VertexPool.GetMaxCapacityBytes()},
                      {"objects", stores.objects}, {"combined_bytes", stores.bytes}});
    }
    store.DestroyAll(opaque, cutout, transparent);
    const auto closed = observe();
    Expect(closed.contextAvailable && !closed.failedQueries && !closed.total.objects,
           "destroy all pass stores");
    tuning.GpuVertexPoolReserveMb = oldReserve;
    tuning.GpuVertexPoolMaxMb = oldLimit;
    return rows;
  };
  UCpuStagingGpuStore cpuStore;
  UMdiVertexPoolStore mdiStore;
  const nlohmann::json report{{"status", "PASS"}, {"schema", "terrain-gpu-buffer-lifecycle.v1"},
      {"cpu_pass_limits", checkPassBudgets(cpuStore)}, {"mdi_pass_limits", checkPassBudgets(mdiStore)},
      {"first", DescribeTerrainGpuBuffers(first)}, {"held", DescribeTerrainGpuBuffers(held)},
      {"aliased", DescribeTerrainGpuBuffers(aliased)}, {"retired", DescribeTerrainGpuBuffers(retired)},
      {"stale", DescribeTerrainGpuBuffers(stale)}, {"packed_pool_expected", expectedPacked},
      {"packed_readback_expected", expectedReadback}, {"queued_predecessor_read_verified", true},
      {"copy_bindings_preserved", true}, {"existing_gl_error_preserved", true},
      {"wrong_context_shutdown_preserves_owner", wrongContextPreserved}, {"packed_destructor_retired", true}};
  std::ofstream out(path);
  out << report.dump(2) << '\n';
  Expect(static_cast<bool>(out), "write the terrain GPU buffer lifecycle result");
}
#endif

void RunCatalogMeshQueueOwners(const char *path)
{
  TestCatalogMeshQueueOwners(path);
}

void RunRunningMeshCatalogJoin(const char *path)
{
  TestRunningMeshCatalogJoin(path);
}

void RunRunningMeshRenderLightCatalog(const char *path)
{
  cutum::running_mesh_render_light_catalog_fixture::Run(path);
}

} // namespace decor_mesh_test
