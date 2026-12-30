#pragma once
#include "Test/TerrainReadAdmissionSourceFixture.h"
#include "Diagnostics/MemoryAccounting/CatalogWorkerSources.h"
#include "Core/Progress/IUProgressSink.h"
#include "Core/Platform/Log.h"

namespace cutum
{
struct TerrainSaveAdmissionSourceProbe
{
  using Json=nlohmann::json;
  using Clock=std::chrono::steady_clock;
  static void Require(bool okay,const char *message){if(!okay)throw std::runtime_error(message);}
  static Json LightSnapshots(const std::filesystem::path &root)
  {
    UWorld world(nullptr,nullptr);
    TerrainReadAdmissionSourceProbe::Configure(world,root);
    auto &p=*world.Persistence;
    Json samples=Json::array();
    for(int count : {8742,17484,65536})
    {
      for(int pass=0;pass<20;++pass)
      {
        Require(p.EnsureLightCacheSignatureCurrent(),"fixture light signature");
        p.LightFlagStore.GetCompleteColumnsMutable().clear();
        for(int i=0;i<count;++i)
          p.LightFlagStore.GetCompleteColumnsMutable().emplace((i%257-128)*3+pass,(i/257-128)*5);
        const auto revision=p.LightFlagStore.MarkDirtyForProbe();
        double snapshot=-1,enqueue=-1;
        size_t copied=0;
        uint64_t saved=0;
        p.SaveColumnLightFlagsIfDirty(&snapshot,&enqueue,&copied,&saved);
        Require(snapshot>=0 && copied==size_t(count) && saved==revision,"snapshot admission");
        const auto deadline=Clock::now()+std::chrono::seconds(5);
        while(!p.IsAsyncChunkIoQuiescent() && Clock::now()<deadline)
        {
          p.TickAsyncChunkIo(world,16,5.0);
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        Require(p.IsAsyncChunkIoQuiescent() && !p.LightFlagStore.IsDirty() && !p.LightFlagStore.IsSaveInFlight(),"flag save acknowledgement");
        const auto expected=p.LightFlagStore.GetCompleteColumns();
        p.LoadColumnLightFlags();
        Require(expected==p.LightFlagStore.GetCompleteColumns(),"flag reload equality");
        samples.push_back({{"count",count},{"pass",pass},{"revision",saved},{"snapshot_ms",snapshot},{"enqueue_ms",enqueue}});
      }
    }
    return samples;
  }
  static void RestoreActualSaveAcks(UWorld &world,std::vector<AsyncChunkSaveRequest> &acks)
  {for(auto &ack:acks)world.Persistence->AsyncChunkIo->CompletedSaves.Push(std::move(ack));acks.clear();}
  static std::shared_ptr<AsyncIoCredit> HoldAuthenticatedVeto(UWorld &world,glm::ivec3 ground)
  {auto &io=*world.Persistence->AsyncChunkIo;auto credit=io.ReserveTerrainWrites(1);
    Require(bool(credit),"real save-veto credit reserved");world.Persistence->ChunkStorage->MarkColumnSavePendingForIo(ground,io,credit);return credit;}
  static void Install(UWorld &world,glm::ivec3 ground,bool geometry=false)
  {
    const glm::ivec3 coord(ground.x,-4,ground.z);UChunk chunk(coord);
    if(geometry)chunk.SetBlockLocal({1,1,1},8);
    UBinaryChunkSerializer codec;
    const auto decoded=codec.Deserialize(codec.Serialize(coord,chunk).bytes,coord,*world.BlockRegistry);
    Require(ApplyTerrainSliceLoad(world.BlockWorld,coord,&decoded,nullptr,{ground,4},4,false),"actual validated signed terrain installed before save");
  }
  static Json SaveBacking(const UWorldPersistence &p)
  {
    StlSourceStorage batches, markers, receipts, pending, stamps, folders, total;
    size_t attempts;
    {
      const auto before = observation::ThreadAttempts;
      batches.Hash(p.PendingAsyncColumnSaveSlices);
      if (p.ChunkStorage) markers.Hash(p.ChunkStorage->PendingSaveColumns);
      receipts.Hash(p.UnloadSaveReceipts);
      for (const auto &[key, batch] : p.PendingAsyncColumnSaveSlices)
        batch.AddBackingStorage(pending);
      for (const auto &[key, receipt] : p.UnloadSaveReceipts)
      {
        receipt.stamp.AddBackingStorage(stamps);
        folders.Text(receipt.folder);
      }
      for (auto part : {batches.bytes, markers.bytes, receipts.bytes, pending.bytes,
                        stamps.bytes, folders.bytes})
      {
        if (!part.supported || part.overflow) total.bytes.supported = false;
        total.Add(part.requested);
      }
      attempts = observation::ThreadAttempts - before;
    }
    Require(!attempts && total.bytes.supported, "passive save owner accounting");
    return {{"batches",batches.bytes.requested},{"markers",markers.bytes.requested},
            {"receipts",receipts.bytes.requested},{"pending",pending.bytes.requested},
            {"stamps",stamps.bytes.requested},{"folders",folders.bytes.requested},
            {"exclusive",total.bytes.requested},{"attempts",attempts}};
  }
  static Json View(const UWorldPersistence &p,const UWorld &world)
  {
    const auto s=p.ReadTerrainSaveAdmissionSource(world);
    Require(s.Complete()&&p.IsTerrainSaveAdmissionSourceBound(world,s),"save source bound to actual owner and producer");
    const auto owners=CatalogWorkerSources::Read(std::array<const UWorld *,2>{&world,&world});
    Require(owners && owners->worlds==1 && owners->receipt_limit==s.receipt_limit &&
            owners->receipts==s.receipts && owners->receipt_catalogs==s.receipts &&
            owners->signatures==size_t(bool(p.LightFlagStore.GetSignatureCatalog())),"R06 catalog owners match save slots");
    const auto domain=owners->Domain();
    Require(domain && BoundCatalogOwnerSource(*domain).save_catalog_slots==257+owners->sessions,
            "R06 receipt capacity is independent of physical writes");
    return {{"receipt_catalogs",owners->receipt_catalogs},{"signatures",owners->signatures},
      {"session_catalogs",owners->session_catalogs},{"sessions",owners->sessions},
      {"save_slots",BoundCatalogOwnerSource(*domain).save_catalog_slots},
      {"backing",SaveBacking(p)},{"batches",s.batches},{"markers",s.markers},{"receipts",s.receipts},
      {"batch_limit",s.batch_limit},{"marker_limit",s.marker_limit},{"receipt_limit",s.receipt_limit},
      {"covered",s.covered},{"save_obligations_upper",*s.SaveObligationsUpper()},
      {"physical_writes",s.io_enabled?s.io.admitted[1]:0},{"ready_acks",s.io_enabled?s.io.completed[1]:0}};
  }
  static void Finish(UWorld &world)
  {
    auto &p=*world.Persistence;Require(p.AsyncChunkIo->WaitIdleFor(std::chrono::seconds(10)),"actual save workers finish");
    p.TickAsyncChunkIo(world,256,1000.0);
    Require(p.PendingAsyncColumnSaveSlices.empty() && !p.AsyncChunkIo->GetOutstandingWriteCount(),"actual ACK consumer retires batch and physical credit");
  }
  static Json CheckEditDuringDelivery(UWorld &world, glm::ivec3 ground)
  {
    auto &p = *world.Persistence;
    auto &io = *p.AsyncChunkIo;
    auto &manager = world.BlockWorld.GetChunkManager();
    const auto first = ground * CHUNK_SIZE + glm::ivec3(3,1,1);
    const auto second = first + glm::ivec3(1,0,0);
    Require(world.AddObject("stone",BlockCenter(first)) && world.ModifiedChunks.count(ground),
            "first public edit marks the terrain dirty");
    Require(!p.TrySaveTerrainColumnForUnload(world,ground) &&
            io.WaitIdleFor(std::chrono::seconds(10)), "older save reaches delivery");
    const auto old = p.UnloadSaveReceipts.at(ground).batch;
    const auto ready = View(p,world);
    Require(old && ready["ready_acks"] == 2 && !p.UnloadSaveReceipts.at(ground).complete &&
            p.UnloadSaveReceipts.at(ground).stamp.Matches(manager), "old data still current before edit");
    Require(world.AddObject("stone",BlockCenter(second)) && world.ModifiedChunks.count(ground) &&
            !p.UnloadSaveReceipts.at(ground).stamp.Matches(manager), "second edit invalidates in-flight stamp");
    Finish(world);
    const auto &prior = p.UnloadSaveReceipts.at(ground);
    Require(prior.complete && prior.success && prior.batch == old && !prior.stamp.Matches(manager) &&
            world.ModifiedChunks.count(ground), "old successful ACK cannot clear later edit");
    Require(!p.TrySaveTerrainColumnForUnload(world,ground) && world.ModifiedChunks.count(ground) &&
            p.ChunkStorage->IsColumnSavePending(ground), "require a new batch for the newer terrain");
    const auto current = p.UnloadSaveReceipts.at(ground).batch;
    Require(current && current != old, "distinct successor batch");
    Finish(world);
    Require(world.ModifiedChunks.count(ground) && p.UnloadSaveReceipts.at(ground).stamp.Matches(manager) &&
            p.TrySaveTerrainColumnForUnload(world,ground) && !world.ModifiedChunks.count(ground) &&
            !p.UnloadSaveReceipts.count(ground) && world.BlockWorld.GetBlock(second)==8,
            "only current receipt allows unload and acknowledges the later edit");
    return {{"older",old},{"current",current},{"ready",ready},{"terminal",View(p,world)},
            {"dirty_after_old",true},{"dirty_after_current",false}};
  }
  static Json PoolLimits(const std::filesystem::path &report)
  {
    Json rows = Json::array();
    for (bool shared : {true, false})
    {
      TerrainReadAdmissionSourceProbe::Gate gate;
      UWorld world(nullptr, nullptr);
      const auto folder = report.string() + (shared ? ".shared" : ".split");
      TerrainReadAdmissionSourceProbe::Configure(world, folder);
      auto &io = *world.Persistence->AsyncChunkIo;
      auto &storage = *world.Persistence->ChunkStorage;
      if (shared)
        io.BackgroundIoPool.reset();
      else if (!io.BackgroundIoPool)
        io.BackgroundIoPool = std::make_unique<UJobThreadPool>(1, "ChunkIoBackground");
      TerrainReadAdmissionSourceProbe::Resume resume{gate};
      TerrainReadAdmissionSourceProbe::Park(io, gate);
      const glm::ivec3 coord(0, -4, 0);
      Install(world, {0, 0, 0}, true);
      const auto load = [&](uint64_t id) {
        return io.RequestLoad(coord, storage, *world.BlockRegistry, folder,
                              {coord, 1}, {}, id, true);
      };
      for (size_t i = 1; i <= 256; ++i)
        Require(load(i), "fill real read queue including light requests");
      auto credit = io.ReserveTerrainWrites(3);
      Require(bool(credit), "reserve receipt, one slice and stale cleanup");
      io.QueueTerrainColumnSave(std::move(credit), {0, 0, 0}, -4, -4, -3,
          storage, folder, world.BlockWorld, std::make_shared<PersistedColumnLight>(), 1);
      const auto write = [&](int x) {
        return io.RequestRemoveChunkSlices({x, 0, 0}, -4, -4, storage, folder);
      };
      for (int i = 1; i <= 253; ++i)
        Require(write(i), "fill remaining terrain write slots");
      Require(io.RequestDiskIndexWarmup(storage, folder) &&
                  io.RequestSaveColumnLightFlags(folder, 1, {}),
              "distinct index and flag credits");
      Require(!load(257) && !write(254) && !io.RequestDiskIndexWarmup(storage, folder) &&
                  !io.RequestSaveColumnLightFlags(folder, 2, {}),
              "each full producer rejects another request");
      const auto full = io.ReadAdmissionSource();
      const auto reads = io.LoadPool.GetPendingJobCount();
      const auto background = io.BackgroundIoPool ? io.BackgroundIoPool->GetPendingJobCount() : 0;
      const auto flags = io.ColumnLightFlagsPool.GetPendingJobCount();
      Require(full.Complete() && io.IsAdmissionSourceBound(full) &&
                  full.admitted == std::array<size_t, 4>{256, 256, 1, 1} &&
                  reads == (shared ? 513u : 256u) && background == (shared ? 0u : 257u) && flags == 1,
              "pending queues correspond to physical leases at saturation");
      io.CancelPending();
      const auto cancelled = io.ReadAdmissionSource();
      Require(cancelled.admitted == std::array<size_t, 4>{0, 0, 1, 0} &&
                  !io.LoadPool.GetPendingJobCount() &&
                  (!io.BackgroundIoPool || !io.BackgroundIoPool->GetPendingJobCount()) &&
                  io.ColumnLightFlagsPool.GetPendingJobCount() == 1,
              "terrain cancellation releases batch and warmup while preserving flags");
      gate.release.store(true);
      Require(io.WaitIdleFor(std::chrono::seconds(5)) &&
                  io.WaitForColumnLightFlagsSaveIdleFor(std::chrono::seconds(5)),
              "all worker gates released");
      auto result = io.DrainColumnLightFlagsSaves();
      Require(result.size() == 1 && result.front().success && io.GetOutstandingFlagSaveCount() == 1,
              "returned flag result retains its credit");
      result.clear();
      const auto retired = io.ReadAdmissionSource();
      Require(retired.admitted == std::array<size_t, 4>{} && io.CompletedLoadsEmpty() &&
                  io.CompletedSavesEmpty(), "all credits retired with no terrain completions");
      rows.push_back({{"shared", shared}, {"pending", {reads, background, flags}},
                      {"full", full.admitted}, {"cancelled", cancelled.admitted},
                      {"retired", retired.admitted}});
    }
    return {{"status", "PASS"}, {"rows", rows}};
  }
  static Json Run(const std::filesystem::path &report)
  {
    UWorld boundary_world(nullptr,nullptr);auto &bp=*boundary_world.Persistence;
    const auto bs=bp.ReadTerrainSaveAdmissionSource(boundary_world);
    const std::array<bool,3> boundary{UAsyncChunkIO::kMaxOutstandingWrites==256,
      !bs.batches&&!bs.markers&&!bs.receipts,
      bs.Complete()&&bp.IsTerrainSaveAdmissionSourceBound(boundary_world,bs)};
    if(boundary!=std::array<bool,3>{true,true,true})return {{"schema","terrain-save-admission-i05.v1"},{"status","FAIL"},
      {"boundary_checks",boundary},{"exception","actual unload-save receipt-cap source boundary"},{"N11_complete",false}};
    const auto root=std::filesystem::path(report.string()+".data-"+std::to_string(Clock::now().time_since_epoch().count()));
    Require(std::filesystem::create_directories(root),"fresh save-admission fixture output");
    Json geometry,returned,pressure,ready,consumed,reused,failure,retried;size_t query_attempts=SIZE_MAX;
    TerrainSaveAdmissionSource retired_world;
    {
      UWorld world(nullptr,nullptr);TerrainReadAdmissionSourceProbe::Configure(world,root/"geometry");
      auto &p=*world.Persistence;auto &io=*p.AsyncChunkIo;auto &storage=*p.ChunkStorage;
      const glm::ivec3 ground(-7,0,5),coord(-7,-4,5);Install(world,ground,true);
      const auto original=world.BlockWorld.GetChunkManager().CaptureTerrainSaveState(coord);
      TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};
      TerrainReadAdmissionSourceProbe::Park(io,gate);
      const auto base=p.ReadTerrainSaveAdmissionSource(world);
      auto missing=base;missing.covered&=~2u;auto zero=base;zero.receipt_limit=0;
      auto overflow=base;overflow.receipt_limit=SIZE_MAX;auto excessive=base;excessive.batches=257;
      auto forged=base;forged.receipt_limit=257;
      Require(!missing.Complete()&&!zero.Complete()&&!overflow.SaveObligationsUpper()&&!excessive.Complete()&&
        !p.IsTerrainSaveAdmissionSourceBound(world,forged),"missing zero overflow and forged save limits reject");
      UWorld other(nullptr,nullptr);Require(!p.IsTerrainSaveAdmissionSourceBound(other,base),"foreign save world rejects");
      const auto world_refs=base.world_identity.use_count();const auto write_refs=base.io.owners[1].use_count();bool query_okay=true;
      {
        std::array<TerrainSaveAdmissionSource,8> sources;observation::Scope refuse(0);
        for(auto &s:sources){s=p.ReadTerrainSaveAdmissionSource(world);query_okay&=s.Complete()&&p.IsTerrainSaveAdmissionSourceBound(world,s);}
        query_attempts=observation::Snapshot().attempts;
      }
      Require(query_okay&&!query_attempts&&base.world_identity.use_count()==world_refs&&base.io.owners[1].use_count()==write_refs,
        "eight fixed save source queries allocate0 and retain no strong owners");
      Require(!p.TrySaveTerrainColumnForUnload(world,ground),"real geometry unload waits for actual save");
      geometry=View(p,world);Require(geometry["physical_writes"]==2&&geometry["batches"]==1&&geometry["markers"]==1&&geometry["receipts"]==1,"one signed geometry slice and light reserve2 actual credits");
      Require(!p.TrySaveTerrainColumnForUnload(world,ground)&&storage.IsColumnSavePending(ground),"pending geometry retains RAM veto");
      gate.release.store(true);Require(io.WaitIdleFor(std::chrono::seconds(10)),"geometry writes complete");
      auto acks=io.DrainSaves();Require(acks.size()==2&&acks[0].success&&acks[1].success,"two genuine geometry ACKs");
      returned=View(p,world);Require(returned["physical_writes"]==2&&returned["ready_acks"]==0&&returned["markers"]==1,"returned ACK vector retains actual write credit and pending marker");
      for(int kind=0;kind<3;++kind){auto wrong=acks[0];wrong.success=false;
        if(kind==0)++wrong.saveBatchId;else if(kind==1)wrong.worldFolder+="-foreign";else ++wrong.coord.x;
        io.CompletedSaves.Push(std::move(wrong));}
      p.TickAsyncChunkIo(world,256,1000.0);
      Require(p.PendingAsyncColumnSaveSlices.size()==1&&storage.IsColumnSavePending(ground)&&!p.UnloadSaveReceipts.at(ground).complete,"foreign batch folder and operation-column ACKs cannot retire actual save");
      io.CompletedSaves.Push(acks[0]);io.CompletedSaves.Push(acks[0]);p.TickAsyncChunkIo(world,256,1000.0);
      Require(p.PendingAsyncColumnSaveSlices.size()==1&&!p.UnloadSaveReceipts.at(ground).complete,"duplicate genuine operation cannot acknowledge remaining operation");
      io.CompletedSaves.Push(std::move(acks[1]));acks.clear();p.TickAsyncChunkIo(world,256,1000.0);
      Require(!storage.IsColumnSavePending(ground)&&!io.GetOutstandingWriteCount()&&p.UnloadSaveReceipts.at(ground).success&&
        p.TrySaveTerrainColumnForUnload(world,ground)&&original==world.BlockWorld.GetChunkManager().CaptureTerrainSaveState(coord),"only complete actual ACK and unchanged resident stamp permit unload");
      const auto before=p.ReadTerrainSaveAdmissionSource(world);
      storage.MarkColumnSavePending({100,0,0});Require(storage.IsColumnSavePending({100,0,0})&&
        !p.ReadTerrainSaveAdmissionSource(world).Complete()&&!p.IsTerrainSaveAdmissionSourceBound(world,before),"single public manual marker is unknown even below cap and invalidates prior source");
      storage.ClearColumnSavePending({100,0,0});Require(p.ReadTerrainSaveAdmissionSource(world).Complete(),"last manual marker clear restores known-empty source");
      const auto check_bad=[&](const std::shared_ptr<AsyncIoCredit> &credit){storage.MarkColumnSavePendingForIo({101,0,0},io,credit);
        Require(storage.IsColumnSavePending({101,0,0})&&!p.ReadTerrainSaveAdmissionSource(world).Complete(),"unauthenticated marker remains veto with unknown bound");storage.ClearColumnSavePending({101,0,0});};
      check_bad({});check_bad(io.ReserveTerrainWrites(0));check_bad(io.ReserveFlagSave());
      {
        UAsyncChunkIO foreign;auto foreign_credit=foreign.ReserveTerrainWrites(1);check_bad(foreign_credit);
        auto own=io.ReserveTerrainWrites(1);storage.MarkColumnSavePendingForIo({102,0,0},io,own);
        Require(p.ReadTerrainSaveAdmissionSource(world).Complete(),"authenticated actual write owner supports marker");
        storage.MarkColumnSavePendingForIo({103,0,0},foreign,foreign_credit);
        Require(!p.ReadTerrainSaveAdmissionSource(world).Complete(),"mixed actual IO owners are unknown");
        storage.ClearColumnSavePending({103,0,0});Require(!p.ReadTerrainSaveAdmissionSource(world).Complete(),"mixed provenance remains unknown until all markers retire");
        storage.ClearColumnSavePending({102,0,0});
      }
      const auto old_folder=p.ReadTerrainSaveAdmissionSource(world);p.SetWorldFolderPath((root/"replacement").string());
      Require(!p.IsTerrainSaveAdmissionSourceBound(world,old_folder),"folder epoch rejects previous save source");
      retired_world=p.ReadTerrainSaveAdmissionSource(world);
      const auto old_read=p.ReadTerrainReadAdmissionSource(world);p.RequestAsyncTerrainColumnSave(other,{0,0,0});
      Require(!p.ReadTerrainSaveAdmissionSource(world).Complete()&&!p.IsTerrainSaveAdmissionSourceBound(world,retired_world)&&
        !p.IsTerrainReadAdmissionSourceBound(world,old_read),"actual foreign-world ingress invalidates save/read provenance without changing game IO behavior");
    }
    Require(!retired_world.Complete(),"retired world source cannot qualify replacement");
    Json lifecycle;
    {
      UWorld world(nullptr,nullptr);
      const auto folder=root/"session";
      TerrainReadAdmissionSourceProbe::Configure(world,folder);
      auto &p=*world.Persistence;
      (void)p.CurrentLightCacheSignature();
      const auto before=View(p,world);
      Require(before["signatures"]==1 && before["sessions"]==0,"signature owns current catalog");
      world.BeginCooperativeSave(folder.string(),false);
      UNullProgressSink sink;
      const auto deadline=Clock::now()+std::chrono::seconds(10);
      Json scanned;
      do
      {
        Require(Clock::now()<deadline && !world.TickCooperativeSave(sink,1),"reach save scan before completion");
        scanned=View(p,world);
        if (scanned["session_catalogs"]==1) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      } while (true);
      world.CancelCooperativeOperation();
      const auto cancelled=View(p,world);
      Require(!world.CoopSession->Active && cancelled["session_catalogs"]==1,
              "cancelled operation still holds Save.Catalog");
      world.BeginCooperativeSave(folder.string(),false);
      const auto reset=View(p,world);
      Require(reset["session_catalogs"]==0 && reset["sessions"]==1,
              "reset releases catalog while preserving the session slot");
      world.CancelCooperativeOperation();
      lifecycle={{"before",before},{"scanned",scanned},{"cancelled",cancelled},{"reset",reset}};
    }
    {
      UWorld world(nullptr,nullptr);TerrainReadAdmissionSourceProbe::Configure(world,root/"pressure");
      auto &p=*world.Persistence;auto &io=*p.AsyncChunkIo;auto &manager=world.BlockWorld.GetChunkManager();
      for(int x=0;x<257;++x)Install(world,{x,0,1});
      const auto resident=manager.GetResidentTerrainColumnCount();const auto state=manager.CaptureTerrainSaveState({0,-4,1});
      TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};TerrainReadAdmissionSourceProbe::Park(io,gate);
      // Full decoded AIR retains its frame metadata as well as light:2 credits.
      // Do not change the production save format to fit a one-credit fixture.
      for(int x=0;x<128;++x)Require(!p.TrySaveTerrainColumnForUnload(world,{x,0,1}),"actual decoded AIR saves await ACK");
      pressure=View(p,world);Require(pressure["batches"]==128&&pressure["markers"]==128&&pressure["receipts"]==128&&pressure["physical_writes"]==256,"128 decoded AIR saves fill actual256 physical credits");
      Require(!p.TrySaveTerrainColumnForUnload(world,{128,0,1})&&!p.PendingAsyncColumnSaveSlices.count({128,0,1})&&
        manager.GetResidentTerrainColumnCount()==resident,"129th save refuses and save admission installs no resident column");
      gate.release.store(true);Require(io.WaitIdleFor(std::chrono::seconds(10)),"256 actual AIR frame/light writes complete");
      ready=View(p,world);Require(ready["ready_acks"]==256&&ready["batches"]==128&&ready["markers"]==128,"ready but unconsumed ACKs preserve pending veto");
      Finish(world);const auto first=View(p,world);Require(first["batches"]==0&&first["markers"]==0&&first["receipts"]==128&&first["physical_writes"]==0,"first wave retires actual pending/physical owners");
      for(int x=128;x<256;++x)Require(!p.TrySaveTerrainColumnForUnload(world,{x,0,1}),"second actual decoded AIR wave awaits ACK");
      const auto second=View(p,world);Require(second["batches"]==128&&second["markers"]==128&&second["receipts"]==256&&second["physical_writes"]==256,"second real wave reaches receipt256 while physical writes stay256");
      Finish(world);consumed=View(p,world);Require(consumed["batches"]==0&&consumed["markers"]==0&&consumed["receipts"]==256&&consumed["physical_writes"]==0,"actual Tick clears pending owners and retains capped cached receipts");
      pressure["after_first_consume"]=first;pressure["second_wave"]=second;
      Require(!p.TrySaveTerrainColumnForUnload(world,{256,0,1})&&p.PendingAsyncColumnSaveSlices.count({256,0,1})&&p.UnloadSaveReceipts.size()==256,"completed receipt reuse admits257th without growing cache beyond256");
      reused=View(p,world);Finish(world);
      Require(p.TrySaveTerrainColumnForUnload(world,{256,0,1})&&manager.GetResidentTerrainColumnCount()==resident&&state==manager.CaptureTerrainSaveState({0,-4,1}),"valid ACK permits unload while original RAM population and incarnation stay unchanged");
    }
    {
      UWorld world(nullptr,nullptr);TerrainReadAdmissionSourceProbe::Configure(world,root/"retry");
      CubatariumSetSuppressErrorDialogs(false); // Verify production retry without masking dialogs.
      auto &p=*world.Persistence;auto &io=*p.AsyncChunkIo;const glm::ivec3 ground(9,0,2);Install(world,ground,true);
      const auto path=std::filesystem::path(UChunkStorageService::ColumnLightFilePath(p.WorldFolderPath,ground));
      std::filesystem::create_directories(path.parent_path());Require(std::filesystem::create_directory(path),"fixture-only target directory creates real write failure");
      Require(!p.TrySaveTerrainColumnForUnload(world,ground),"failed write starts as actual pending save");Finish(world);
      failure=View(p,world);const auto &failed=p.UnloadSaveReceipts.at(ground);
      Require(failed.complete&&!failed.success&&!p.TrySaveTerrainColumnForUnload(world,ground)&&!io.GetOutstandingWriteCount()&&
        world.BlockWorld.GetBlock({9*CHUNK_SIZE+1,-63,2*CHUNK_SIZE+1})==8,"failed actual ACK keeps RAM and default retry delay without user prompt");
      Require(std::filesystem::remove(path),"remove only empty fixture target directory");
      p.UnloadSaveReceipts.at(ground).retryAfter=Clock::now()-std::chrono::seconds(2);
      Require(!p.TrySaveTerrainColumnForUnload(world,ground),"actual expired failed receipt retries same coordinate");Finish(world);
      retried=View(p,world);Require(p.UnloadSaveReceipts.at(ground).success,"correct retry receives real success ACK");
      world.BlockWorld.SetBlock({9*CHUNK_SIZE+1,-63,2*CHUNK_SIZE+1},0);
      Require(!p.TrySaveTerrainColumnForUnload(world,ground)&&p.PendingAsyncColumnSaveSlices.count(ground),"edited stamp cannot acknowledge later resident edits");Finish(world);
      Require(p.TrySaveTerrainColumnForUnload(world,ground)&&world.BlockWorld.GetBlock({9*CHUNK_SIZE+1,-63,2*CHUNK_SIZE+1})==0,"new actual ACK acknowledges exact edited stamp");
    }
    return {{"schema","terrain-save-admission-i05.v1"},{"status","PASS_SCOPED_N11_II_I05_SAVE_ADMISSION"},{"boundary_checks",boundary},
      {"geometry",geometry},{"returned",returned},{"pressure",pressure},{"ready",ready},{"consumed",consumed},{"reused",reused},{"failure",failure},{"retried",retried},
      {"catalog_lifecycle",lifecycle},{"source_query_count",8},{"source_query_requests",query_attempts},{"strong_owner_counts_unchanged",true},{"model_guards",true},
      {"manual_and_credit_provenance_controls",true},{"stale_and_duplicate_ack_controls",true},{"ram_overlap_preserved",true},
      {"actual_write_failure_and_quiet_retry",true},{"edited_stamp_preserved",true},{"foreign_ingress_and_folder_epoch_rejected",true},{"world_retirement_rejected",true},
      {"error_dialog_suppression_disabled",true},
      {"fixture_clock_control","Only existing failed receipt retry deadline expired after default delay refusal."},{"N11_complete",false},{"whole_N_qualified",false}};
  }
};
}
