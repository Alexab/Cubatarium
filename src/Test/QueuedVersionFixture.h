#pragma once
#include "WorldGen/Core/WorldGenVersionBounds.h"
#include "WorldGen/Core/CooperativePopulateDispatch.h"
#include "Test/CatalogQueueOwnersCommon.h"
#include <filesystem>

static nlohmann::json TestQueuedVersions(const std::filesystem::path &output)
{
  using namespace catalog_queue_test;
  using F=UObjectFeatureConfigStorage;
  using R=UWorldGenRefs;
  using History=WorldGenPublicationHistory;
  using Bounds=WorldGenVersionBounds;
  using Kind=ImmutableCatalogInputSource::Kind;
  Require(!Bounds::Read(),"missing application interval");
  History history;
  const auto folder=output.parent_path()/output.stem();
  Require(std::filesystem::create_directory(folder),"fresh queue fixture");
  auto save=[&](const char *name,const Json &data){
    std::ofstream file(folder/name);
    file<<data.dump();
    file.close();
    Require(bool(file),"version fixture write");
  };
  auto pack=[&](size_t n){
    save("pack.json",{{"id",std::string(n,'p')}});
    Require(UWorldGenPack::LoadFromDirectory(folder.string()),"publish pack");
  };
  auto features=[&](size_t n){
    save("features.json",{{"vegetation",Json::array({{{"object",std::string(n,'t')},{"biomes",Json::array({"plains"})}}})}});
    Require(F::LoadFromFile(folder/"features.json"),"publish features");
    const auto active=F::GetSnapshot();
    Require(active->Vegetation.size()==1 && active->Vegetation.front().ObjectName.size()==n,
            "vegetation rule and requested payload");
  };
  auto refs=[&](size_t n){
    save("refs.json",{{"slots",{{"tree",{{"block_names",Json::array({std::string(n,'r')})}}}}}});
    Require(R::LoadFromFile(folder/"refs.json"),"publish refs");
  };
  auto refBytes=[]{
    const auto r=R::GetInputSourceSnapshot();
    const auto source=r.source.ReadFor(r.root,Kind::Refs);
    Require(source.supported && !source.overflow,"exact refs source");
    return source.requested;
  };
  auto single=[]{
    ReleaseCallingThreadCatalogReads();
    auto b=Bounds::Read();
    Require(b && b->packs==1 && b->features==1 && b->refs==1,"only active roots");
    return *b;
  };
  struct Populator final:IUChunkPopulator
  {
    std::atomic<size_t> calls{};
    ChunkPopulateResult Populate(const ChunkPopulateRequest &r) override
    {
      UWorldGenContentPinScope pin(r.content);
      History::Sample sample;
      Require(History::Read(*GetPinnedWorldGenContent(),sample),"queued snapshot match");
      const auto &s=pin.Get();
      const auto family=ReadFeaturesRefsInputFamily({s.Features,sample.features},{s.Refs,sample.refs});
      Require(family.Current().supported && ReadPackRegistryInputFamily({s.Pack,sample.pack}).Current().supported &&
              &UWorldGenPack::Get()==s.Pack.get() && &F::Get()==s.Features.get() &&
              R::GetSlot("tree")==&s.Refs->at("tree"),"actual pinned catalogs");
      ++calls;
      ChunkPopulateResult result;
      result.coord=r.chunkCoord;
      result.token=r.token;
      return result;
    }
  } populator;
  UCompletedJobQueue<ChunkPopulateResult> completed;
  UJobThreadPool pool(1,"QueuedVersions");
  auto enqueue=[&](int i){
    ChunkPopulateRequest r{};
    r.chunkCoord={i,0,0};
    r.content=CaptureWorldGenContentSnapshot();
    EnqueueCooperativePopulate(pool,&populator,r,&completed);
  };
  pack(4096);features(8192);refs(10);
  const auto initial=single();
  const auto small=refBytes();
  Gate gate;
  pool.Enqueue([&]{gate.Pause();});
  gate.Wait();
  enqueue(0);enqueue(1);
  features(10);
  enqueue(2);
  refs(16384);
  const auto large=refBytes();
  const auto secondPair=ReadFeaturesRefsInputFamily(F::GetInputSourceSnapshot(),R::GetInputSourceSnapshot()).Current();
  enqueue(3);
  const auto jobs=InspectCooperativeDispatch(pool,&populator,&completed);
  UCompletedJobQueue<ChunkPopulateResult> unrelated;
  Populator other;
  Require(jobs && jobs->pool.pending==4 && jobs->pool.active==1 && jobs->requestBytes &&
          jobs->pendingBytes==4*jobs->requestBytes && jobs->activeUpper==jobs->requestBytes &&
          !InspectCooperativeDispatch(pool,&populator,&unrelated) &&
          !InspectCooperativeDispatch(pool,&other,&completed),"bind exact cooperative dispatch endpoints");
  pack(10);features(20);refs(20);
  ReleaseCallingThreadCatalogReads();
  auto before=Bounds::Read();
  Require(before && before->packs==2 && before->features==3 && before->refs==3 &&
          before->packBytes==initial.packBytes && large>small &&
          secondPair.supported && before->pairBytes>secondPair.requested_heap_upper &&
          before->pairBytes>initial.pairBytes &&
          before->pairBytes==initial.pairBytes-small+large,"independent maxima and shared identities");
  gate.Release();
  Require(pool.WaitIdleFor(std::chrono::seconds(10)) && populator.calls==4 && completed.Size()==4,
          "all queued jobs completed");
  const auto after=single();
  Require(initial.packTotal==initial.packBytes && initial.refTotal==small &&
          initial.featureTotal+small==initial.pairBytes && after.packTotal==after.packBytes &&
          after.refTotal+after.featureTotal==after.pairBytes &&
          before->packTotal==initial.packBytes+after.packBytes &&
          before->refTotal==small+large+after.refTotal &&
          before->featureTotal==initial.pairBytes-small+secondPair.requested_heap_upper-large+after.featureTotal,
          "four queued aliases retain only two packs and three independent features and refs");
  Require(initial.factoryTotal && initial.factoryTotal==after.factoryTotal &&
          before->factoryTotal>2*initial.factoryTotal && before->factoryTotal<3*initial.factoryTotal,
          "independent factory counts");
  Require(after.pairBytes<before->pairBytes && after.packBytes<before->packBytes,"no result retention");
  Gate cancel;
  pool.Enqueue([&]{cancel.Pause();});
  cancel.Wait();
  enqueue(4);
  pack(12);features(12);refs(12);
  ReleaseCallingThreadCatalogReads();
  const auto held=Bounds::Read();
  Require(held && held->packs==2 && held->features==2 && held->refs==2,"cancel cohort pending");
  pool.CancelPendingJobs();
  const auto retired=InspectCooperativeDispatch(pool,&populator,&completed);
  Require(retired && !retired->pendingBytes,"cancelled wrappers released");
  const auto drained=single();
  Require(held->packTotal==drained.packTotal+after.packTotal &&
          held->featureTotal==drained.featureTotal+after.featureTotal &&
          held->refTotal==drained.refTotal+after.refTotal &&
          held->factoryTotal==drained.factoryTotal+after.factoryTotal,"cancel drops exact old payload and factories");
  cancel.Release();
  Require(pool.WaitIdleFor(std::chrono::seconds(10)) && populator.calls==4 && completed.Size()==4,
          "cancel releases without dispatch");
  return {{"status","PASS"},{"packs",before->packs},{"features",before->features},{"refs",before->refs},
          {"totals",{before->packTotal,before->featureTotal,before->refTotal,before->factoryTotal}},
          {"components",{small,large,after.refTotal,initial.factoryTotal}},
          {"cancel_delta",{held->packTotal-drained.packTotal,held->featureTotal-drained.featureTotal,
                           held->refTotal-drained.refTotal,held->factoryTotal-drained.factoryTotal}},
          {"pair",before->pairBytes},{"expected",initial.pairBytes-small+large},{"pack",before->packBytes},
          {"initial_pair",initial.pairBytes},{"second_pair",secondPair.requested_heap_upper},
          {"after_pair",after.pairBytes},{"after_pack",after.packBytes},{"completed",completed.Size()},
          {"wrapper",jobs->requestBytes},{"pending_bytes",jobs->pendingBytes},
          {"active_upper",jobs->activeUpper},{"endpoint_controls",true},
          {"cancel_retired",true},{"whole",false}};
}
