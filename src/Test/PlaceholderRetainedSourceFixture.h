#pragma once
#include "Diagnostics/MemoryAccounting/PlaceholderSourceEnvelope.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Test/OrdinaryNewObservation.h"
#include <array>
#include <climits>
#include <fstream>
#include <stdexcept>

namespace cutum::placeholder_retained_fixture
{
using Json=nlohmann::json;
namespace fs=std::filesystem;
inline Json Snapshot(const PlaceholderRetainedSourceSnapshot &s)
{return {{"structural",s.structural_heap_upper},{"pixels",s.pixel_heap_upper},{"path_units",s.path_units},{"pixel_count",s.pixel_count},{"generation",s.generation},{"known",s.known},{"overflow",s.overflow},{"qualified",s.Qualified()}};}
struct Walk:StlSourceStorage
{
  NameStorageEnvelope pixels{0,StlSourceStorage::SupportedProfile(),false};size_t pixel_count{};
  void Path(const fs::path &path) noexcept {Text(path.native());}
  template<class T> void Map(const T &table) noexcept {Hash(table);}
  void Vector(const std::vector<uint8_t> &value) noexcept
  {NameStorageAdd(pixels,NameStorageBufferRequest(value.capacity(),1,pixels));++pixel_count;}
};
inline bool Exact(const UPlaceholderTextureCache &cache)
{
  const auto before=observation::Snapshot();const auto source=cache.GetRetainedSourceSnapshot();Walk actual;cache.InspectStorage(actual);const auto after=observation::Snapshot();
  return source.known&&!source.overflow&&actual.bytes.supported&&!actual.bytes.overflow&&!actual.pixels.overflow&&
    source.structural_heap_upper==actual.bytes.requested&&source.pixel_heap_upper==actual.pixels.requested&&source.pixel_count==actual.pixel_count&&
    before.attempts==after.attempts&&before.live==after.live;
}
inline bool Pixels(const UPlaceholderTextureCache &cache,const std::string &stem,int size)
{
  UTextureBaseStorage storage;cache.RegisterAll(storage);const auto found=storage.GetBaseTextures().find(stem);
  if(found==storage.GetBaseTextures().end())return false;const auto *p=found->second.GetPixelData();
  if(!p||p->Width!=size||p->Height!=size||p->Rgba.size()!=size_t(size)*size*4)return false;
  if(size==16){uint64_t h=14695981039346656037ull;for(auto b:p->Rgba)h=(h^b)*1099511628211ull;return h==0xfbc66fccbb979734ull;}return true;
}
struct Probe
{
  PlaceholderOperationAdmission entry;PlaceholderRetainedSourceSnapshot after;
  CatalogCandidateEnvelope bound;
  size_t before_live{},peak{},delta{},requests{},before_attempts{},before_count{},after_count{};
  bool success{};
  static void Before(void *ctx,const PlaceholderOperationAdmission &a) noexcept
  {
    auto &p=*static_cast<Probe *>(ctx);p.entry=a;++p.before_count;p.bound=BoundPlaceholderSource(ReadPlaceholderSourceInput(a.entry),a.block_name_bytes,a.tile_size);
    std::lock_guard lock(observation::StateMutex);p.before_live=observation::State.live;p.before_attempts=observation::State.attempts;observation::State.peak=p.before_live;
  }
  static void After(void *ctx,const PlaceholderOperationAdmission &,bool success,const PlaceholderRetainedSourceSnapshot &after) noexcept
  {
    auto &p=*static_cast<Probe *>(ctx);p.after=after;p.success=success;++p.after_count;
    std::lock_guard lock(observation::StateMutex);p.peak=observation::State.peak;p.delta=p.peak-p.before_live;p.requests=observation::State.attempts-p.before_attempts;
    observation::State.fail_after=SIZE_MAX;
  }
  bool Good(const UPlaceholderTextureCache &cache,size_t name,int tile,bool succeeded=true) const
  {return before_count==1&&after_count==1&&success==succeeded&&entry.owner_identity==reinterpret_cast<uintptr_t>(&cache)&&entry.block_name_bytes==name&&entry.tile_size==tile&&
    entry.entry.known&&after.known&&!entry.entry.overflow&&!after.overflow&&after.generation==entry.entry.generation+1&&bound.supported&&!bound.overflow&&delta<=bound.requested_heap_upper;}
  Json Row() const
  {return {{"entry",Snapshot(entry.entry)},{"after",Snapshot(after)},{"owner",entry.owner_identity},{"name_bytes",entry.block_name_bytes},{"tile",entry.tile_size},
    {"before_count",before_count},{"after_count",after_count},{"success",success},{"before_live",before_live},{"observed_peak",peak},{"observed_difference",delta},{"requests",requests},
    {"additional_upper",bound.requested_heap_upper},{"supported",bound.supported},{"overflow",bound.overflow}};}
};
struct OldLayout
{
  fs::path path;glm::vec3 background;int tile;size_t maximum;
  std::unordered_map<std::string,TexturePixelData> pixels;
  using Rows=std::list<std::pair<std::string,std::string>>;Rows rows;
  std::unordered_map<std::string_view,Rows::iterator> index;
};
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path output(reportPath);if(fs::exists(output))return 1;
  Json report={{"schema","placeholder-current-retained-operation-source.v1"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool good,const char *label){report["checks"].push_back({{"check",label},{"passed",good}});if(!good){++failures;if(!report.contains("first_failure"))report["first_failure"]=label;}};
  try
  {
    const auto root=output.parent_path()/(output.stem().string()+"-owned-files");if(fs::exists(root))throw std::runtime_error("fresh placeholder-source fixture root required");
    {UPlaceholderTextureCache warm(root/"warm-provider",16,glm::vec3(.2f));(void)warm.GetOrCreateStem("warm",0,16);}
    const std::string name(40,'o');UPlaceholderTextureCache ordinary(root/"ordinary",16,glm::vec3(.2f));const auto ordinaryStem=ordinary.GetOrCreateStem(name,0,16);
    check(ordinaryStem.size()==13&&ordinaryStem.rfind("__ph_",0)==0&&Pixels(ordinary,ordinaryStem,16),"ordinary null-consumer cache preserves exact stems and pixel policy");
    auto witnessed=std::make_unique<UPlaceholderTextureCache>(root/"witnessed",16,glm::vec3(.2f));Probe normal;const PlaceholderOperationConsumer consumer{&normal,Probe::Before,Probe::After};std::string stem;
    {observation::Scope epoch;stem=witnessed->GetOrCreateStem(name,0,16,&consumer);}auto counts=observation::Snapshot();
    check(stem==ordinaryStem&&Pixels(*witnessed,stem,16),"witnessed cache preserves exact stems and pixel policy");
    const bool declared=ordinary.GetRetainedSourceSnapshot().known&&normal.Good(*witnessed,name.size(),16)&&Exact(*witnessed);
    witnessed.reset();stem.clear(); // Retire the measured owner before another isolated epoch.
    check(declared,"constructor and actual same-call producer qualify source without diagnostic initialization");
    report["normal"]=normal.Row();report["ordinary_source"]=Snapshot(ordinary.GetRetainedSourceSnapshot());
    report["layout"]={{"M",sizeof(UBlockMergeRegistry)},{"cache_old_layout",sizeof(OldLayout)},{"cache",sizeof(UPlaceholderTextureCache)},
      {"metadata",UPlaceholderTextureCache::SourceMetadataBytes()},{"snapshot",sizeof(PlaceholderRetainedSourceSnapshot)},{"admission",sizeof(PlaceholderOperationAdmission)},{"consumer",sizeof(PlaceholderOperationConsumer)}};
#if defined(_MSVC_STL_VERSION)&&_ITERATOR_DEBUG_LEVEL==0
    report["layout"]["cache_coallocation"]=sizeof(std::_Ref_count_obj2<UPlaceholderTextureCache>);
#endif
    if(declared)
    {
      const std::string collisionA="collision_asset_119dd336068b3c23",collisionB="collision_asset_b85df5af9754de83";
      struct Case {const char *id;size_t seeds,limit;std::string key;int tile;bool disk,hit,collision;};
      const std::array<Case,8> cases{{{"cold16",0,2,"candidate",16,false,false,false},{"warm_long_key",0,2,std::string(40,'h'),16,false,true,false},
        {"disk16",0,2,"candidate",16,true,false,false},{"evict16",1,1,"candidate",16,false,false,false},{"rehash65",64,128,"candidate",16,false,false,false},
        {"collision_shared_eviction",1,1,collisionB,16,false,false,true},{"tile129",0,2,"candidate",129,false,false,false},{"long_key8193",0,2,std::string(8193,'k'),16,false,false,false}}};
      const auto prepare=[&](const Case &c,const fs::path &folder){if(c.disk){UPlaceholderTextureCache prior(folder,16,glm::vec3(.2f),c.limit);(void)prior.GetOrCreateStem(c.key,0,c.tile);}
        auto cache=std::make_unique<UPlaceholderTextureCache>(folder,16,glm::vec3(.2f),c.limit);
        for(size_t i=0;i<c.seeds;++i)(void)cache->GetOrCreateStem(c.collision?collisionA:"seed_"+std::to_string(i),0,16);
        if(c.hit)(void)cache->GetOrCreateStem(c.key,0,c.tile);return cache;};
      bool exact=true,bounded=true,allPrefixes=true,retired=true,liveExact=true;size_t prefixes=0;Json result=Json::array();
      for(const auto &c:cases)
      {
        auto cache=prepare(c,root/(std::string(c.id)+"-baseline"));exact=exact&&Exact(*cache);Probe probe;const PlaceholderOperationConsumer observer{&probe,Probe::Before,Probe::After};
        {observation::Scope epoch;stem=cache->GetOrCreateStem(c.key,0,c.tile,&observer);}counts=observation::Snapshot();
        const bool good=probe.Good(*cache,c.key.size(),c.tile)&&Exact(*cache)&&Pixels(*cache,stem,c.tile)&&cache->GetEntryCount()<=c.limit;
        exact=exact&&good;bounded=bounded&&good&&probe.requests>0&&probe.requests<=256;const auto attempts=probe.requests;
        cache.reset();stem.clear();retired=retired&&!observation::Snapshot().live&&!observation::Snapshot().blocks;
        Json trials=Json::array();
        if(good&&attempts>0&&attempts<=256)for(size_t i=0;i<attempts;++i)
        {
          cache=prepare(c,root/(std::string(c.id)+"-prefix-"+std::to_string(i)));Probe denied;const PlaceholderOperationConsumer failed{&denied,Probe::Before,Probe::After};bool threw=false;
          {observation::Scope epoch(i);try{stem=cache->GetOrCreateStem(c.key,0,c.tile,&failed);}catch(const std::bad_alloc &){threw=true;}}
          counts=observation::Snapshot();const bool rollback=threw&&counts.refusals>0&&denied.Good(*cache,c.key.size(),c.tile,false)&&Exact(*cache);
          stem=cache->GetOrCreateStem(c.key,0,c.tile);const bool retry=Exact(*cache)&&Pixels(*cache,stem,c.tile)&&cache->GetEntryCount()<=c.limit;
          allPrefixes=allPrefixes&&rollback&&retry;trials.push_back({{"index",i},{"threw",threw},{"refusals",counts.refusals},{"rollback_exact",rollback},{"retry_exact",retry},{"phase",denied.Row()}});
          cache.reset();stem.clear();retired=retired&&!observation::Snapshot().live&&!observation::Snapshot().blocks;++prefixes;
        }
        result.push_back({{"id",c.id},{"passed",good},{"baseline",probe.Row()},{"allocation_prefixes",trials}});
      }
      // Separate full-owner witness. Shell and retained payload are distinct,
      // and the independent walk/query itself makes no allocator requests.
      {observation::Scope epoch;auto cache=std::make_unique<UPlaceholderTextureCache>(root/"full-owner",16,glm::vec3(.2f),2);auto a=cache->GetOrCreateStem(std::string(80,'a'),0,16);
        const auto snapshot=cache->GetRetainedSourceSnapshot();const auto live=observation::Snapshot();liveExact=Exact(*cache)&&live.live==sizeof(UPlaceholderTextureCache)+snapshot.Qualified();}
      retired=retired&&!observation::Snapshot().live&&!observation::Snapshot().blocks;
      report["cases"]=result;report["allocation_prefixes"]=prefixes;report["full_owner_live_exact"]=liveExact;
      check(exact&&liveExact&&sizeof(UPlaceholderTextureCache)==sizeof(OldLayout)+32&&UPlaceholderTextureCache::SourceMetadataBytes()==32&&sizeof(PlaceholderRetainedSourceSnapshot)==48,"current retained source exactly matches independent walk and observed live owner memory");
      check(bounded,"actual prospective source bounds all allocating cases and reports only current entry owners");
      check(allPrefixes&&prefixes>0,"all finite allocation prefixes preserve truthful retained counters after rollback and exact retry");
      UPlaceholderTextureCache shared(root/"shared",16,glm::vec3(.2f),2);const auto a=shared.GetOrCreateStem(collisionA,0,16),b=shared.GetOrCreateStem(collisionB,0,16);const auto two=shared.GetRetainedSourceSnapshot();
      bool collision=a==b&&a=="__ph_e61552fa"&&shared.GetEntryCount()==2&&two.pixel_count==1&&two.pixel_heap_upper==1024&&Exact(shared);
      (void)shared.GetOrCreateStem("third",0,16);collision=collision&&Pixels(shared,b,16)&&Exact(shared);(void)shared.GetOrCreateStem("fourth",0,16);UTextureBaseStorage remaining;shared.RegisterAll(remaining);
      collision=collision&&remaining.GetBaseTextures().count(b)==0&&Exact(shared);check(collision,"shared-stem collision charges one pixel payload and retires it only at last key");
      auto unknown=two;unknown.known=false;const auto unqualified=ReadPlaceholderSourceInput(unknown);const auto diagnostic=MeasurePlaceholderSourceInput(shared);
      check(!unqualified.supported&&unknown.Qualified()==0&&diagnostic.supported&&!ReadPlaceholderSourceInput(unknown).supported,"unknown snapshot and real old-constructor control never requalify through inspection");
      PlaceholderRetainedSourceSnapshot overflow;overflow.known=true;overflow.structural_heap_upper=SIZE_MAX;overflow.pixel_heap_upper=1;const auto input=ReadPlaceholderSourceInput(overflow);const auto bound=BoundPlaceholderSource(input,SIZE_MAX,INT_MAX);size_t bytes=0;
      check(!overflow.Qualified()&&input.overflow&&!input.supported&&bound.overflow&&!CheckedRgbaByteCount(SIZE_MAX,SIZE_MAX,bytes),"checked source and pixel overflow remain unsupported without huge allocations");
      check(retired,"all isolated cache epochs retire every observed request");
    }
  }
  catch(const std::exception &error){report["exception"]=error.what();check(false,"fixture completed");}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_SCOPED_CURRENT_PLACEHOLDER_SOURCE_ATLAS_OPEN";
  report["scope"]="Cache producer prerequisite only. Distinct shared cache object/control and returned owners remain separate. A01 atlas/runtime/IDs and whole qualification remain OPEN; prefix31 unchanged.";
  std::ofstream out(output,std::ios::binary);out<<report.dump(2)<<'\n';out.close();return !out||failures?1:0;
}
} // namespace cutum::placeholder_retained_fixture
