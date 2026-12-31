#pragma once
#include "Test/MutableMergeRetainedSourceFixture.h"
#include "ResourcePacks/MutableMergeRetainedSource.h"
#include <array>

namespace cutum::mutable_stock_source_fixture
{
namespace fs=std::filesystem;using Json=nlohmann::json;
struct CachePayload:mutable_merge_retained_fixture::Payload
{
  template<class L>void List(const L &v){StlSourceStorage::List(v);}
};
struct Captured
{
  MutableMergeSourceCertificate source;observation::Counts observed;
  size_t payload{},cache_payload{},cache_shell{},result_payload{},rows{},overlay_rows{},overlay_capacity{};
  bool exact{},covered{},inspect_noalloc{};
};
struct Payload:mutable_merge_retained_fixture::Payload
{
  size_t overlay_rows{},overlay_capacity{};
  template<class V>void Vector(const V &v){StlSourceStorage::VectorBacking(v);
    using Overlay=std::pair<BlockDefinition,std::array<std::string,6>>;
    if constexpr(std::is_same_v<typename V::value_type,Overlay>){overlay_rows=v.size();overlay_capacity=v.capacity();}}
};
inline Captured Capture(const UBlockMergeRegistry &owner,const std::shared_ptr<UPlaceholderTextureCache> &cache,
    const RuntimeOverlayFlushResult *result=nullptr)
{
  Captured out;const auto before=observation::Snapshot();Payload actual;owner.InspectStorage(actual,nullptr,nullptr,&out.source);
  out.payload=actual.bytes.requested;out.overlay_rows=actual.overlay_rows;out.overlay_capacity=actual.overlay_capacity;out.rows=owner.GetCubeDescriptors().size();
  if(cache){CachePayload children;cache->InspectStorage(children);out.cache_payload=children.bytes.requested;
#if defined(_MSVC_STL_VERSION)&&_ITERATOR_DEBUG_LEVEL==0
    out.cache_shell=sizeof(std::_Ref_count_obj2<UPlaceholderTextureCache>);
#endif
  }
  if(result){Payload escaped;escaped.Vector(result->PatchedDescriptors);for(const auto &d:result->PatchedDescriptors)escaped.Descriptor(d);escaped.Vector(result->RemovedBlockIds);out.result_payload=escaped.bytes.requested;}
  out.observed=observation::Snapshot();out.inspect_noalloc=before.attempts==out.observed.attempts&&before.live==out.observed.live;
  out.covered=actual.bytes.supported&&!actual.bytes.overflow&&out.source.known&&!out.source.overflow&&out.source.Qualified()>=out.payload;
#if defined(_MSVC_STL_VERSION)&&_ITERATOR_DEBUG_LEVEL==0
  out.exact=out.observed.live==out.payload+sizeof(std::_Ref_count_obj2<UBlockMergeRegistry>)+out.cache_shell+out.cache_payload+out.result_payload;
#endif
  return out;
}
inline Json Describe(const Captured &v)
{
  return {{"source",v.source.Qualified()},{"generation",v.source.generation},{"kind",static_cast<unsigned>(v.source.kind)},
    {"known",v.source.known},{"overflow",v.source.overflow},{"M_named_verification",v.payload},{"cache_named_separate",v.cache_payload},
    {"cache_coallocation_separate",v.cache_shell},{"returned_patch_separate",v.result_payload},{"ordinary_live",v.observed.live},
    {"ordinary_peak_observation_only",v.observed.peak},{"attempts",v.observed.attempts},{"overlay_rows",v.overlay_rows},{"overlay_capacity",v.overlay_capacity},
    {"descriptors",v.rows},{"source_covers_M",v.covered},{"actual_owner_sum_equals_live",v.exact},{"inspection_zero_alloc",v.inspect_noalloc}};
}
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path path(reportPath);if(fs::exists(path)){std::cerr<<"fresh stock source report required\n";return 1;}
  Json report={{"schema","mutable-merge-stock-source-fixture.v1"},{"status","FAIL"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool okay,const char *label){report["checks"].push_back({{"check",label},{"passed",okay}});if(!okay){++failures;if(!report.contains("first_failure"))report["first_failure"]=label;}};
  try{
    const auto root=path.parent_path()/(path.stem().string()+"-owned-files");if(fs::exists(root))throw std::runtime_error("fresh stock fixture root required");fs::create_directories(root);
    std::array<BlockDefinition,9> defs;std::array<std::array<std::string,6>,9> stems;
    for(size_t i=0;i<9;++i){auto &d=defs[i];d.Name="stock_"+std::to_string(i)+"_"+std::string(129,'n');d.DisplayName=std::string(i?129:4097,'d');
      d.Types={std::string(257,'t'),"solid"};d.DigGroups.rehash(64);d.DigGroups[std::string(129,'g')]=3;d.Hardness=static_cast<float>(i+1);
      for(auto &s:stems[i])s=std::string(129,'s');}
    auto replacement=defs[3];replacement.DisplayName="short";replacement.Types={"solid"};replacement.DigGroups.clear();
    auto unsupported=defs[0];unsupported.Name="unsupported_stock_input";unsupported.DigGroups.max_load_factor(0.5f);
    const std::string synthetic="stock_synthetic_"+std::string(129,'z');std::array<std::string,9> missing;
    for(size_t i=0;i<missing.size();++i)missing[i]="not_registered_"+std::to_string(i)+"_"+std::string(65,'m');
    // Existing ordinary placeholder path, no fabricated pixels or GL context.
    {auto warm=std::make_shared<UPlaceholderTextureCache>(root/"warm",16,glm::vec3(.2f),8);(void)warm->GetOrCreateStem("warm",0,16);auto warmOwner=std::make_shared<UBlockMergeRegistry>();warmOwner->Rebuild({},warm,16);(void)warmOwner->ResolveBlockName("stone");}
    std::array<Captured,9> inserted;std::array<Captured,10> lifecycle;std::array<Captured,9> missingRows;
    bool values=true,duplicateNoop=false,tierNoop=false,staleBinding=false,flushValues=false;size_t firstPatched{},removedIds{},secondPatched{};
    MutableMergeSourceAggregate oneAlias,manyAlias;size_t placeholderObjects{},manyPlaceholderObjects{};observation::Counts final;
    {
      observation::Scope epoch;auto cache=std::make_shared<UPlaceholderTextureCache>(root/"cache",16,glm::vec3(.2f),8);auto owner=std::make_shared<UBlockMergeRegistry>();owner->Rebuild({},cache,16);
      for(size_t i=0;i<9;++i){values=values&&owner->RegisterRuntimeBlock(defs[i],stems[i])==BLOCK_AIR;inserted[i]=Capture(*owner,cache);}
      owner->RegisterRuntimeBlock(replacement,stems[3]);lifecycle[0]=Capture(*owner,cache);
      auto patch=owner->FlushRuntimeOverlay();firstPatched=patch.PatchedDescriptors.size();lifecycle[1]=Capture(*owner,cache,&patch);
      for(const auto &d:defs)values=values&&owner->LookupBlockName(d.Name)!=BLOCK_AIR;
      patch={};owner->ResolveBlockName(synthetic);lifecycle[2]=Capture(*owner,cache);
      const auto sameId=owner->LookupBlockName(synthetic);const auto sameGen=lifecycle[2].source.generation;const auto sameUpper=lifecycle[2].source.Qualified();
      duplicateNoop=owner->ResolveBlockName(synthetic)==sameId&&owner->GetMutableSourceCertificate().generation==sameGen&&owner->RetainedMutableSourceUpper()==sameUpper;
      tierNoop=owner->ResolveBlockName("stone")==BLOCK_AIR&&owner->GetMutableSourceCertificate().generation==sameGen&&owner->RetainedMutableSourceUpper()==sameUpper;
      const auto deletedId=owner->LookupBlockName(defs[2].Name);owner->UnregisterRuntimeBlock(defs[2].Name);lifecycle[3]=Capture(*owner,cache);staleBinding=owner->LookupBlockName(defs[2].Name)==deletedId;
      for(size_t i=0;i<missing.size();++i){owner->UnregisterRuntimeBlock(missing[i]);missingRows[i]=Capture(*owner,cache);}
      lifecycle[4]=Capture(*owner,cache);const auto beforeRepeat=lifecycle[4].source.Qualified();owner->UnregisterRuntimeBlock(missing[0]);lifecycle[5]=Capture(*owner,cache);
      values=values&&beforeRepeat==lifecycle[5].source.Qualified();patch=owner->FlushRuntimeOverlay();removedIds=patch.RemovedBlockIds.size();secondPatched=patch.PatchedDescriptors.size();lifecycle[6]=Capture(*owner,cache,&patch);
      flushValues=owner->LookupBlockName(defs[2].Name)==BLOCK_AIR&&owner->LookupBlockName(synthetic)!=BLOCK_AIR&&patch.RemovedBlockIds.size()==1&&patch.RemovedBlockIds[0]==deletedId;
      patch={};
      {std::lock_guard lock(observation::StateMutex);observation::State.active=false;}
      {CatalogRuntimeDomain once,many;once.Merge(owner);once.Placeholder(cache);for(int i=0;i<64;++i){many.Merge(owner);many.Placeholder(cache);}oneAlias=once.MergeRetainedSource();manyAlias=many.MergeRetainedSource();placeholderObjects=once.Catalogs().Objects(CatalogObjectKind::Placeholder);manyPlaceholderObjects=many.Catalogs().Objects(CatalogObjectKind::Placeholder);}
      {std::lock_guard lock(observation::StateMutex);observation::State.active=true;}
      owner->RegisterRuntimeBlock(unsupported,{});lifecycle[7]=Capture(*owner,cache);owner->FlushRuntimeOverlay();lifecycle[8]=Capture(*owner,cache);
      owner->Rebuild({},cache,16);lifecycle[9]=Capture(*owner,cache);values=values&&owner->HasRuntimeOverlay();owner.reset();cache.reset();final=observation::Snapshot();
    }
    bool allKnown=true,allExact=true;const std::array<size_t,9> expectedCaps{1,2,3,4,6,6,9,9,9};
    for(size_t i=0;i<9;++i){allKnown=allKnown&&inserted[i].covered&&inserted[i].source.kind==MutableMergeSourceCertificate::Kind::RuntimeRegister&&inserted[i].overlay_rows==i+1&&inserted[i].overlay_capacity==expectedCaps[i];allExact=allExact&&inserted[i].exact&&inserted[i].inspect_noalloc;}
    check(values,"ordinary register values and existing natural vector capacities remain intact");
    check(allKnown&&allExact,"nine known-input registrations carry prospective current source across natural overlay growth");
    check(lifecycle[0].covered&&lifecycle[0].exact&&lifecycle[0].overlay_rows==9&&lifecycle[0].source.Qualified()<inserted[8].source.Qualified(),"duplicate replacement removes old logical child terms without retaining historical peaks");
    check(firstPatched==9&&lifecycle[1].covered&&lifecycle[1].exact&&lifecycle[1].rows==9&&lifecycle[1].result_payload>0,"normal placeholder-enabled flush updates M source and counts returned patch as separate owner");
    check(lifecycle[2].covered&&lifecycle[2].exact&&lifecycle[2].rows==10&&lifecycle[2].cache_payload>0,"ordinary synthetic publication transfers known source children while shared cache stays separate");
    check(duplicateNoop&&tierNoop,"ordinary duplicate and TierA no-op keep same source generation and current bytes");
    check(staleBinding&&lifecycle[3].covered&&lifecycle[3].exact&&lifecycle[3].overlay_rows==8&&lifecycle[3].rows==10,"unregister retires current row and overlay but preserves old descriptor binding until ordinary flush");
    bool removedKnown=true;for(const auto &v:missingRows)removedKnown=removedKnown&&v.covered&&v.exact&&v.inspect_noalloc;
    check(removedKnown&&lifecycle[5].source.Qualified()==lifecycle[4].source.Qualified(),"missing and repeated unregister update current removed-set growth once with no historical accumulation");
    check(flushValues&&removedIds==1&&secondPatched==8&&lifecycle[6].covered&&lifecycle[6].exact&&lifecycle[6].rows==9,"second flush clears removed-set children and rebuilds existing bindings without changing ordinary outputs");
    check(oneAlias.owners==1&&oneAlias.known==1&&!oneAlias.unknown&&oneAlias.Qualified()==manyAlias.Qualified()&&manyAlias.owners==1&&placeholderObjects==1&&manyPlaceholderObjects==1,"same-lock alias64 deduplicates M certificate and shared placeholder separately");
    check(!lifecycle[7].source.known&&!lifecycle[8].source.known&&!lifecycle[9].source.known&&lifecycle[7].source.Qualified()==0&&lifecycle[8].source.Qualified()==0&&lifecycle[9].source.Qualified()==0,"unsupported input profile and subsequent flush/rebuild remain unknown0 without post-census promotion");
    check(final.live==0&&final.blocks==0,"ordinary M shared cache returned patch and same-call temporaries retire0");
    for(const auto &v:inserted)report["registration"].push_back(Describe(v));for(const auto &v:lifecycle)report["lifecycle"].push_back(Describe(v));for(const auto &v:missingRows)report["missing_unregistration"].push_back(Describe(v));
    Captured noCacheRegistered,noCacheFlushed,noCacheRemoved;bool noCacheValues=false;
    {observation::Scope epoch;auto owner=std::make_shared<UBlockMergeRegistry>();owner->Rebuild({},nullptr,16);owner->RegisterRuntimeBlock(defs[0],stems[0]);noCacheRegistered=Capture(*owner,{});
      auto patch=owner->FlushRuntimeOverlay();noCacheFlushed=Capture(*owner,{},&patch);noCacheValues=patch.PatchedDescriptors.empty()&&owner->LookupBlockName(defs[0].Name)==BLOCK_AIR;
      owner->UnregisterRuntimeBlock(defs[0].Name);owner->FlushRuntimeOverlay();noCacheRemoved=Capture(*owner,{});owner.reset();final=observation::Snapshot();}
    check(noCacheValues&&noCacheRegistered.covered&&noCacheFlushed.covered&&noCacheRemoved.covered&&noCacheRegistered.exact&&noCacheFlushed.exact&&noCacheRemoved.exact&&final.live==0,"legacy no-placeholder flush preserves outputs and truthful retained source without requiring publication");
    report["no_placeholder"]={Describe(noCacheRegistered),Describe(noCacheFlushed),Describe(noCacheRemoved)};
    Captured refusal,unknownRetry,freshRetry;bool threw=false,originalEmpty=false;size_t refused=0,beforeAttempt=0;
    {observation::Scope epoch;auto owner=std::make_shared<UBlockMergeRegistry>();owner->Rebuild({},nullptr,16);
      {std::lock_guard lock(observation::StateMutex);beforeAttempt=observation::State.attempts;observation::State.fail_after=beforeAttempt;}
      try{owner->RegisterRuntimeBlock(defs[0],stems[0]);}catch(const std::bad_alloc &){threw=true;}
      {std::lock_guard lock(observation::StateMutex);refused=observation::State.refusals;observation::State.fail_after=SIZE_MAX;}
      refusal=Capture(*owner,{});originalEmpty=!owner->HasRuntimeOverlay();owner->RegisterRuntimeBlock(defs[0],stems[0]);unknownRetry=Capture(*owner,{});owner.reset();
      owner=std::make_shared<UBlockMergeRegistry>();owner->Rebuild({},nullptr,16);owner->RegisterRuntimeBlock(defs[0],stems[0]);freshRetry=Capture(*owner,{});owner.reset();final=observation::Snapshot();}
    check(threw&&refused==1&&originalEmpty&&!refusal.source.known&&refusal.source.Qualified()==0,"one actual incoming-copy refusal follows declaration and leaves original empty output plus unknown0");
    check(!unknownRetry.source.known&&unknownRetry.source.Qualified()==0&&freshRetry.covered&&freshRetry.exact&&final.live==0&&final.blocks==0,"unknown retry remains0 while fresh supported retry carries current source and retires0");
    report["one_refusal"]={{"before_attempt",beforeAttempt},{"refusals",refused},{"refused",Describe(refusal)},{"unknown_retry",Describe(unknownRetry)},{"fresh_retry",Describe(freshRetry)}};
#if defined(_MSVC_STL_VERSION)&&_ITERATOR_DEBUG_LEVEL==0&&defined(_WIN64)
    check(sizeof(MutableMergeRetainedComponents)==72&&sizeof(UBlockMergeRegistry)==704&&sizeof(std::_Ref_count_obj2<UBlockMergeRegistry>)==720&&sizeof(MutableMergeSourceCertificate)==40&&sizeof(MutableMergeSourceAggregate)==40&&UBlockMergeRegistry::SourceLayout().merged_node==584,"component ledger72 is inline with unchanged certificate40 aggregate40 and mapped node584");
    report["layout"]={{"components",sizeof(MutableMergeRetainedComponents)},{"registry",sizeof(UBlockMergeRegistry)},{"coallocation",sizeof(std::_Ref_count_obj2<UBlockMergeRegistry>)},
      {"certificate",sizeof(MutableMergeSourceCertificate)},{"aggregate",sizeof(MutableMergeSourceAggregate)},{"merged_node",UBlockMergeRegistry::SourceLayout().merged_node},
      {"overlay_value",sizeof(std::pair<BlockDefinition,std::array<std::string,6>>)},
      {"overlay_nothrow_move_constructible",std::is_nothrow_move_constructible_v<std::pair<BlockDefinition,std::array<std::string,6>>>}};
#endif
  }catch(const std::exception &error){++failures;report["exception"]=error.what();}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_SCOPED_STOCK_MUTABLE_SOURCE";
  report["scope"]="Supported known input/entry profile, exactly four existing mutators. Prospective local component source before target writes, final current certificate after success; no new whole-M scan. Returned patch/cache/object/control, parser/operation peaks, all-nine/default-owner binding/C05/C06/E12/full S0-S6 remain separateOPEN. Observed peak is not a cap.";
  std::ofstream out(path,std::ios::binary);out<<report.dump(2)<<'\n';if(!out)return 1;std::cout<<"mutable_stock_source status="<<report["status"].get<std::string>()<<" failures="<<failures<<'\n';return failures?1:0;
}
} // namespace cutum::mutable_stock_source_fixture
