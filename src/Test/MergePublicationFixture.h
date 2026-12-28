#pragma once
#include "Test/OrdinaryNewObservation.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Core/Memory/StlSourceStorage.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Diagnostics/MemoryAccounting/MergePublicationEnvelope.h"
#include <nlohmann/json.hpp>
#include <cmath>
#include <fstream>
#include <limits>
#include <optional>

namespace merge_publication_fixture
{
using Json=nlohmann::json;
inline Json Textures(const cutum::UTextureBaseStorage &storage)
{
  Json out=Json::object();for(const auto &row:storage.GetBaseTextures()){
    const auto *pixels=row.second.GetPixelData();out[row.first]={{"name",row.second.GetName()},{"path",row.second.GetFileName()}};
    if(pixels)out[row.first]["pixels"]={{"w",pixels->Width},{"h",pixels->Height},{"rgba",pixels->Rgba}};
  }return out;
}
inline void Prior(cutum::UTextureBaseStorage &out)
{
  out.Register("pack/common","prior_common");out.Register("keep",std::string(4097,'k'));
  cutum::TexturePixelData p;p.Width=p.Height=1;p.Rgba={3,7,11,255};out.RegisterPixels("prior_pixels",std::move(p));
}
inline std::vector<cutum::ResourcePackManifest> Packs(const std::filesystem::path &root)
{
  std::vector<cutum::ResourcePackManifest> packs(3);
  for(int i=0;i<3;++i){auto &p=packs[i];p.Id=i==2?"absent":"pack";p.Root=root/std::to_string(i);p.EffectivePriority=i;
    if(i==2)continue;const auto dir=p.Root/"textures/blocks";std::filesystem::create_directories(dir);
    for(const auto *name:{"common.png","unique.png","ignored.PNG"}){std::ofstream out(dir/name);out<<"registration path marker";}
    std::filesystem::create_directories(dir/"directory.png");
  }return packs;
}
inline int Baseline(const char *path)
{
  using namespace cutum;
  const auto root=std::filesystem::path("build/desktop-msvc/s4-publication-fixtures");const auto packs=Packs(root);
  UBlockMergeRegistry merge;merge.Rebuild(packs,nullptr,16);std::vector<MergedCubeDesc> needed(1);needed[0].Stems.fill("missing_stem");
  Json report={{"schema","merge-publication-baseline.v1"},{"cases",Json::array()}};size_t reproduced=0;
  for(bool additive:{false,true}){
    std::optional<UTextureBaseStorage> out;out.emplace();Prior(*out);
    {observation::Scope scope;if(additive)merge.RegisterMissingTextureStems(*out,needed);else merge.PopulateTextureBaseStorage(*out);}
    const auto normal=observation::State;out.reset();if(observation::State.live || observation::State.blocks)return 1;
    for(size_t prefix=0;prefix<normal.attempts;++prefix){out.emplace();Prior(*out);const auto before=Textures(*out);bool refused=false;
      {observation::Scope scope(prefix);try{if(additive)merge.RegisterMissingTextureStems(*out,needed);else merge.PopulateTextureBaseStorage(*out);}catch(const std::bad_alloc &){refused=true;}}
      const bool changed=Textures(*out)!=before;out.reset();if(observation::State.live || observation::State.blocks)return 1;
      if(refused && changed){++reproduced;report["cases"].push_back({{"route",additive?"missing_stem_refresh":"full_replacement"},{"prefix",prefix},{"old_target_changed",true},{"normal_attempts",normal.attempts},{"normal_peak",normal.peak}});break;}
    }
  }
  report["status"]=reproduced==2?"REPRODUCED":"FAIL";
  if(path){std::ofstream out(path);out<<report.dump(2)<<'\n';}std::cout<<report.dump()<<std::endl;return reproduced==2?0:1;
}
inline cutum::TexturePublicationDomain TextureDomain(const std::vector<cutum::ResourcePackManifest> &packs,
    const std::shared_ptr<cutum::UPlaceholderTextureCache> &cache)
{
  cutum::TexturePublicationDomain d;d.packs=packs.size();d.placeholder=bool(cache);if(cache)d.cache=cutum::MeasurePlaceholderSourceInput(*cache);
  for(const auto &p:packs){d.id_max_bytes=std::max(d.id_max_bytes,p.Id.size());const auto dir=p.Root/"textures"/"blocks";
    d.max_path_units=std::max(d.max_path_units,dir.native().size());if(!std::filesystem::is_directory(dir))continue;
    for(const auto &e:std::filesystem::directory_iterator(dir)){d.max_path_units=std::max(d.max_path_units,e.path().native().size());if(e.path().extension()==".png")++d.png_rows;}
  }return d;
}
inline size_t TargetUpper(const cutum::UTextureBaseStorage &target)
{
  cutum::detail::CatalogStorageInspector inspector;target.InspectStorage(inspector);bool overflow=false;
  const auto result=cutum::detail::MergeCensusUpper(inspector.Result,overflow);return overflow?SIZE_MAX:result;
}
inline Json Definitions(const cutum::BlockDefinitionCatalog &catalog)
{
  Json result=Json::object();for(const auto &row:catalog.ById){const auto &d=row.second;result[d.Name]={{"id",row.first},{"definition_id",d.Id},{"display",d.DisplayName},{"hardness",d.Hardness},{"types",d.Types},{"dig",d.DigGroups}};}
  return result;
}
inline bool DefinitionSourceLifecycle(const cutum::UBlockMergeRegistry &larger,
                                      const cutum::UBlockMergeRegistry &smaller,
                                      Json &report)
{
  using namespace cutum;
  constexpr auto firstId=static_cast<BlockId>(kPackBlockIdMin+300);
  const auto largerEnvelope=BoundDefinitionPublication(InspectDefinitionPublication(larger));
  const auto smallerEnvelope=BoundDefinitionPublication(InspectDefinitionPublication(smaller));
  if(!largerEnvelope.supported || !smallerEnvelope.supported || largerEnvelope.overflow || smallerEnvelope.overflow ||
     largerEnvelope.requested_heap_upper<=smallerEnvelope.requested_heap_upper ||
     largerEnvelope.requested_heap_upper>SIZE_MAX-smallerEnvelope.requested_heap_upper)
    return false;

  // Use the actual thread-local reader to retain the larger publication.
  UBlockDefinitionStorage::ReleaseThreadReads();
  std::optional<UBlockDefinitionStorage> out(std::in_place);
  {observation::Scope scope;larger.PopulateBlockDefinitionStorage(*out);}
  const auto oldLive=observation::State.live;
  const auto oldPeak=observation::State.peak;
  const auto oldBlocks=observation::State.blocks;
  auto old=out->GetCatalogSnapshot();
  const auto *oldRow=out->GetById(firstId);
  const auto oldTag=old->RetainedPublicationSourceUpper();
  std::weak_ptr<const BlockDefinitionCatalog> retired=old;

  // Keep the successful allocation epoch while refusing the first new request.
  observation::State.fail_after=observation::State.attempts;
  bool refused=false;
  observation::State.active=true;
  try{smaller.PopulateBlockDefinitionStorage(*out);}catch(const std::bad_alloc &){refused=true;}
  observation::State.active=false;
  const bool refusalPreserved=refused && observation::State.refusals==1 &&
      observation::State.live==oldLive && out->GetCatalogSnapshot()==old &&
      old->RetainedPublicationSourceUpper()==oldTag &&
      UBlockDefinitionStorage::GetThreadReadSnapshots()[0]==old;

  observation::State.fail_after=SIZE_MAX;
  observation::State.peak=oldLive;
  observation::State.active=true;
  smaller.PopulateBlockDefinitionStorage(*out);
  observation::State.active=false;
  const auto combinedPeak=observation::State.peak;
  const auto pairedLive=observation::State.live;
  const auto pairedBlocks=observation::State.blocks;
  const auto current=out->GetCatalogSnapshot();
  const auto currentTag=current->RetainedPublicationSourceUpper();
  const auto stagingUpper=largerEnvelope.requested_heap_upper+smallerEnvelope.requested_heap_upper;
  const auto retainedMax=std::max(oldTag,currentTag);
  const bool paired=oldTag==largerEnvelope.requested_heap_upper && currentTag==smallerEnvelope.requested_heap_upper &&
      current!=old && oldRow && oldRow->DisplayName.size()==8193 && current->ById.size()==17 &&
      oldPeak<=oldTag && oldLive<=oldTag && pairedLive>oldLive && combinedPeak<=stagingUpper;
  const auto currentLive=pairedLive>=oldLive?pairedLive-oldLive:0;
  old.reset();
  {
    const auto held=UBlockDefinitionStorage::GetThreadReadSnapshots()[0];
    // Omitting the TLS-only old catalog would understate the supplied maximum.
    const bool oldRead=held && !held.owner_before(retired) && !retired.owner_before(held);
    report["current_only_omits_larger_owner"]=oldRead && !retired.expired() &&
        held->RetainedPublicationSourceUpper()==retainedMax && retainedMax>currentTag &&
        observation::State.live==pairedLive;
  }
  UBlockDefinitionStorage::ReleaseThreadReads();
  const auto weakOnlyBytes=observation::State.live>=currentLive?
      observation::State.live-currentLive:0;
  const auto currentBlocks=pairedBlocks>=oldBlocks?pairedBlocks-oldBlocks:0;
  const auto weakOnlyBlocks=observation::State.blocks>=currentBlocks?
      observation::State.blocks-currentBlocks:0;
  const bool weakOnly=retired.expired() && weakOnlyBytes==largerEnvelope.shared_blocks_bytes && weakOnlyBlocks==1;
  retired.reset();
  const bool oldRetired=observation::State.live==currentLive && observation::State.blocks==currentBlocks &&
      current->RetainedPublicationSourceUpper()==currentTag && currentLive<=currentTag;

  // Mutable copies carry no evidence about a constructor that they did not use.
  BlockDefinitionCatalog detached(*current),assigned;
  assigned=*current;
  const bool copiesUnqualified=detached.RetainedPublicationSourceUpper()==0 &&
      assigned.RetainedPublicationSourceUpper()==0;
  out.reset();
  report["prior_tag"]=oldTag;
  report["current_tag"]=currentTag;
  report["live_with_both"]=pairedLive;
  report["retained_max_with_both"]=retainedMax;
  report["retained_max_after_old_payload_release"]=currentTag;
  report["prior_requested_live"]=oldLive;
  report["current_requested_live"]=currentLive;
  report["prior_requested_blocks"]=oldBlocks;
  report["current_requested_blocks"]=currentBlocks;
  report["blocks_with_both"]=pairedBlocks;
  report["weak_only_blocks"]=weakOnlyBlocks;
  report["weak_only_coallocation_bytes"]=weakOnlyBytes;
  report["staging_peak"]=combinedPeak;
  report["new_version_staging_upper"]=smallerEnvelope.requested_heap_upper;
  report["staging_upper"]=stagingUpper;
  report["refusal_preserved_catalog_and_tls"]=refusalPreserved;
  report["detached_copies_unqualified"]=copiesUnqualified;
  // The current local snapshot still owns the current allocation on return.
  return paired && refusalPreserved && report["current_only_omits_larger_owner"].get<bool>() &&
      weakOnly && oldRetired && copiesUnqualified && observation::State.live==currentLive;
}

inline int Accepted(const char *path)
{
  using namespace cutum;namespace fs=std::filesystem;
  const auto root=fs::path("build/desktop-msvc/s4-publication-fixtures/accepted");auto packs=Packs(root/"textures");
  auto cache=std::make_shared<UPlaceholderTextureCache>(root/"cache",16,glm::vec3(0.2f),8);
  Json expected=Json::object();bool golden=true;
  for(int i=0;i<4;++i){const auto stem=cache->GetOrCreateStem("publication_"+std::to_string(i),0,16);
    std::ifstream in(root/"cache"/(stem+".rgba"),std::ios::binary);in.seekg(12);std::vector<uint8_t> pixels(1024);in.read(reinterpret_cast<char *>(pixels.data()),pixels.size());
    uint64_t hash=14695981039346656037ull;for(auto byte:pixels)hash=(hash^byte)*1099511628211ull;golden=golden && in.good() && hash==0xfbc66fccbb979734ull;
    expected[stem]={{"name",stem},{"path",""},{"pixels",{{"w",16},{"h",16},{"rgba",pixels}}}};
  }
  const auto dir=packs[1].Root/"textures"/"blocks";
  for(const auto *stem:{"common","unique","directory"}){const std::string key=std::string("pack/")+stem;expected[key]={{"name",key},{"path",(dir/(std::string(stem)+".png")).string()}};}
  auto merge=std::make_unique<UBlockMergeRegistry>();merge->Rebuild(packs,cache,16);
  std::vector<MergedCubeDesc> needed(1);needed[0].Stems.fill("missing_stem");
  Json report={{"schema","merge-publication-source.v1"},{"texture_cases",Json::array()},{"definition_cases",Json::array()}};size_t failures=golden?0:1,texturePrefixes=0,definitionPrefixes=0;
  for(bool additive:{false,true}){
    const auto domain=TextureDomain(packs,cache);const auto bound=BoundTexturePublication(domain);std::optional<UTextureBaseStorage> out;out.emplace();Prior(*out);
    const auto before=Textures(*out);auto wanted=additive?before:Json::object();for(auto it=expected.begin();it!=expected.end();++it)wanted[it.key()]=it.value();
    {observation::Scope scope;if(additive)merge->RegisterMissingTextureStems(*out,needed);else merge->PopulateTextureBaseStorage(*out);}
    const auto normal=observation::State;const bool ok=Textures(*out)==wanted && bound.supported && !bound.overflow && normal.peak<=bound.requested_heap_upper;
    out.reset();if(!ok || observation::State.live || observation::State.blocks)++failures;
    report["texture_cases"].push_back({{"route",additive?"missing_stem_refresh":"full_replacement"},{"pass",ok},{"peak",normal.peak},{"upper",bound.requested_heap_upper},{"attempts",normal.attempts},{"png_registration_rows",domain.png_rows}});
    if(ok)for(size_t i=0;i<normal.attempts;++i){out.emplace();Prior(*out);bool refused=false;
      {observation::Scope scope(i);try{if(additive)merge->RegisterMissingTextureStems(*out,needed);else merge->PopulateTextureBaseStorage(*out);}catch(const std::bad_alloc &){refused=true;}}
      if(!refused || Textures(*out)!=before || observation::State.live || observation::State.blocks || observation::State.peak>bound.requested_heap_upper)++failures;
      {observation::Scope scope;if(additive)merge->RegisterMissingTextureStems(*out,needed);else merge->PopulateTextureBaseStorage(*out);}
      if(Textures(*out)!=wanted)++failures;out.reset();if(observation::State.live || observation::State.blocks)++failures;++texturePrefixes;
    }
  }
  // The all-present route borrows all descriptor text and allocates nothing.
  UTextureBaseStorage have;Prior(have);std::vector<MergedCubeDesc> present(257);for(auto &d:present)d.Stems.fill("keep");
  const auto haveBefore=Textures(have);{observation::Scope scope(0);merge->RegisterMissingTextureStems(have,present);}
  const bool presentNoAlloc=observation::State.attempts==0 && Textures(have)==haveBefore;if(!presentNoAlloc)++failures;
  // Prepared commit must work with a persistent zero-allocation allowance.
  UTextureBaseStorage commit,prepared;Prior(commit);prepared.Register("pack/common","prepared_common");
  TexturePixelData p;p.Width=p.Height=1;p.Rgba={17,31,53,255};prepared.RegisterPixels("added",std::move(p));
  const auto *node=&prepared.GetBaseTextures().at("added");const auto *pixelData=node->GetPixelData()->Rgba.data();
  {observation::Scope scope(0);commit.MergePrepared(std::move(prepared));}
  bool noAllocCommit=observation::State.attempts==0 && &commit.GetBaseTextures().at("added")==node && node->GetPixelData()->Rgba.data()==pixelData &&
      commit.GetBaseTextures().at("pack/common").GetFileName()=="prepared_common" && commit.GetBaseTextures().count("keep")==1;
  UTextureBaseStorage swapped;swapped.Register("swapped","source");{observation::Scope scope(0);commit.Swap(swapped);commit.MergePrepared(std::move(commit));}
  noAllocCommit=noAllocCommit && !observation::State.attempts && commit.GetBaseTextures().count("swapped")==1;if(!noAllocCommit)++failures;
  // Prior and prepared targets coexist in one observation epoch.
  std::optional<UTextureBaseStorage> overlap;
  {observation::Scope scope;overlap.emplace();Prior(*overlap);}
  const auto entry=TargetUpper(*overlap);const auto entryObserved=observation::State.live;const auto bound=BoundTexturePublication(TextureDomain(packs,cache));
  observation::State.peak=observation::State.live;observation::State.active=true;merge->PopulateTextureBaseStorage(*overlap);observation::State.active=false;
  const auto peak=observation::State.peak;const bool combined=entryObserved<=entry && peak<=entry+bound.requested_heap_upper && Textures(*overlap)==expected;
  overlap.reset();if(!combined || observation::State.live || observation::State.blocks)++failures;
  report["texture_prior_current"]={{"pass",combined},{"entry_observed",entryObserved},{"entry_upper",entry},{"peak",peak},{"upper",entry+bound.requested_heap_upper}};
  // Definition construction publishes exactly once after all fallible copies.
  std::unique_ptr<UBlockMergeRegistry> smallerDefinitions,largerDefinitions;
  for(size_t rows:{size_t{0},size_t{17},size_t{65}}){
    auto inputs=Packs(root/("definitions_"+std::to_string(rows)));Json wanted=Json::object();
    const auto blockDir=inputs[0].Root/"blocks";fs::create_directories(blockDir);
    for(size_t i=0;i<rows;++i){const auto name="definition_"+std::to_string(i);const auto id=static_cast<BlockId>(kPackBlockIdMin+300+i);
      Json data={{"name",name},{"id",id},{"displayName",std::string(i==0?8193:129,'d')},{"hardness",float(i+1)},{"types",Json::array({"solid",std::string(33,'t')})},{"dig",{{"groups",{{std::string(37,'g'),int(i+2)}}}}}};
      data["textures"]=Json::array({"common","common","common","common","common","common"});
      {std::ofstream file(blockDir/(name+".json"));file<<data.dump();}
      wanted[name]={{"id",id},{"definition_id",id},{"display",data["displayName"]},{"hardness",float(i+1)},{"types",data["types"]},{"dig",data["dig"]["groups"]}};
    }
    auto source=std::make_unique<UBlockMergeRegistry>();
    auto &definitions=*source;
    definitions.Rebuild(inputs,nullptr,16);
    DefinitionPublicationInput domain;
    bool sourceInspectionRefused=false;
    {observation::Scope scope(0);
      try{domain=InspectDefinitionPublication(definitions);}catch(const std::bad_alloc &){sourceInspectionRefused=true;}}
    const bool sourceHasNoRequests=!sourceInspectionRefused && observation::State.attempts==0;
    const auto b=BoundDefinitionPublication(domain);
    const auto prepare=[](){auto out=std::make_unique<UBlockDefinitionStorage>();BlockDefinition old;old.Id=91;old.Name="prior_definition";old.DisplayName=std::string(8193,'o');out->ReplaceAll({{old.Id,old}},{{old.Name,old.Id}});return out;};
    auto out=prepare();auto prior=out->GetCatalogSnapshot();
    const auto priorTransfer=BoundPreparedDefinitionPublication(prior->ById,prior->NameToId);
    const auto priorTag=prior->RetainedPublicationSourceUpper();
    {observation::Scope scope;definitions.PopulateBlockDefinitionStorage(*out);}const auto normal=observation::State;
    const auto currentTag=out->GetCatalogSnapshot()->RetainedPublicationSourceUpper();
    const bool layout=StlSourceStorage::SupportedProfile() && sizeof(void*)==8 &&
        sizeof(BlockDefinitionCatalog)==144 && sizeof(DefinitionPublicationInput)==32 &&
        b.shared_blocks_bytes==160;
    const bool payloadMatchesSource=Definitions(*out->GetCatalogSnapshot())==wanted &&
        prior->ById.at(91).Name=="prior_definition";
    const bool sourceTagQualified=currentTag==b.requested_heap_upper;
    const bool ok=payloadMatchesSource &&
        sourceHasNoRequests && layout && b.supported && !b.overflow && normal.peak<=b.requested_heap_upper &&
        domain.rows==rows && domain.reserve_rows==rows && sourceTagQualified &&
        priorTransfer.supported && !priorTransfer.overflow && priorTag==priorTransfer.retained_catalog_upper;
    out.reset();prior.reset();if(!ok || observation::State.live || observation::State.blocks)++failures;
    report["definition_cases"].push_back({{"rows",rows},{"reserve_rows",domain.reserve_rows},
        {"copied_heap_upper",domain.copied_heap_upper},{"source_supported",domain.supported},{"source_overflow",domain.overflow},
        {"pass",ok},{"peak",normal.peak},{"retained_live",normal.live},{"retained_blocks",normal.blocks},{"upper",b.requested_heap_upper},
        {"attempts",normal.attempts},{"retained_source_upper",currentTag},{"source_inspection_zero_requests",sourceHasNoRequests},
        {"layout_qualified",layout},{"payload_matches_source",payloadMatchesSource},
        {"source_tag_qualified",sourceTagQualified},{"prior_retained_source_upper",priorTag},
        {"input_inline_bytes",sizeof(DefinitionPublicationInput)},
        {"source_inspector_inline_bytes",sizeof(DefinitionPublicationInspector)},
        {"catalog_inline_bytes",sizeof(BlockDefinitionCatalog)},{"source_coallocation_bytes",b.shared_blocks_bytes}});
    if(ok)for(size_t i=0;i<normal.attempts;++i){out=prepare();prior=out->GetCatalogSnapshot();bool refused=false;
      {observation::Scope scope(i);try{definitions.PopulateBlockDefinitionStorage(*out);}catch(const std::bad_alloc &){refused=true;}}
      if(!refused || out->GetCatalogSnapshot()!=prior || prior->RetainedPublicationSourceUpper()!=priorTag ||
         observation::State.live || observation::State.blocks || observation::State.peak>b.requested_heap_upper)++failures;
      {observation::Scope scope;definitions.PopulateBlockDefinitionStorage(*out);}
      if(Definitions(*out->GetCatalogSnapshot())!=wanted || prior->ById.at(91).Name!="prior_definition" ||
         out->GetCatalogSnapshot()->RetainedPublicationSourceUpper()!=currentTag ||
         observation::State.attempts!=normal.attempts)++failures;
      out.reset();prior.reset();if(observation::State.live || observation::State.blocks)++failures;++definitionPrefixes;
    }
    if(rows==65){
      {observation::Scope scope;out=prepare();}prior=out->GetCatalogSnapshot();const auto entryObserved=observation::State.live;
      size_t entryUpper=0;bool overflow=false;
      {detail::CatalogStorageInspector inspector;inspector.Blocks(prior);
        entryUpper=detail::MergeCensusUpper(inspector.Result,overflow)+sizeof(UBlockDefinitionStorage)+64;}
      observation::State.peak=observation::State.live;observation::State.active=true;definitions.PopulateBlockDefinitionStorage(*out);observation::State.active=false;
      const auto combinedPeak=observation::State.peak;
      const bool paired=!overflow && entryObserved<=entryUpper && combinedPeak<=entryUpper+b.requested_heap_upper &&
          prior->ById.at(91).DisplayName==std::string(8193,'o') && Definitions(*out->GetCatalogSnapshot())==wanted;
      out.reset();prior.reset();if(!paired || observation::State.live || observation::State.blocks)++failures;
      report["definition_prior_current"]={{"pass",paired},{"entry_observed",entryObserved},{"entry_upper",entryUpper},{"peak",combinedPeak},{"upper",entryUpper+b.requested_heap_upper}};
    }
    if(rows==17)smallerDefinitions=std::move(source);
    if(rows==65)largerDefinitions=std::move(source);
  }
  Json lifecycle=Json::object();
  const bool heldSourcePass=DefinitionSourceLifecycle(*largerDefinitions,*smallerDefinitions,lifecycle) &&
      observation::State.live==0 && observation::State.blocks==0;
  lifecycle["all_request_owners_released"]=observation::State.live==0 && observation::State.blocks==0;
  lifecycle["pass"]=heldSourcePass;
  report["definition_source_lifecycle"]=std::move(lifecycle);
  if(!heldSourcePass)++failures;

  // A removed definition can leave a bound name until the next normalization.
  auto &reserveSource=*smallerDefinitions;
  constexpr const char *orphanName="definition_0";
  const auto orphanId=reserveSource.LookupBlockName(orphanName);
  reserveSource.UnregisterRuntimeBlock(orphanName);
  const auto reserveInput=InspectDefinitionPublication(reserveSource);
  auto noReserve=reserveInput;
  noReserve.reserve_rows=0;
  const auto reserveBound=BoundDefinitionPublication(reserveInput);
  const auto noReserveBound=BoundDefinitionPublication(noReserve);
  bool orphanOutput=false;
  {
    UBlockDefinitionStorage reserveOutput;
    {observation::Scope scope;reserveSource.PopulateBlockDefinitionStorage(reserveOutput);}
    const auto published=reserveOutput.GetCatalogSnapshot();
    const auto boundName=published->NameToId.find(orphanName);
    orphanOutput=orphanId!=BLOCK_AIR && published->ById.size()==16 &&
        published->ById.find(orphanId)==published->ById.end() && published->NameToId.size()==17 &&
        boundName!=published->NameToId.end() && boundName->second==orphanId &&
        published->RetainedPublicationSourceUpper()==reserveBound.requested_heap_upper &&
        observation::State.peak<=reserveBound.requested_heap_upper;
  }
  const bool reservePass=orphanOutput && reserveInput.rows==16 && reserveInput.reserve_rows==17 &&
      reserveBound.supported && !reserveBound.overflow &&
      reserveBound.requested_heap_upper>noReserveBound.requested_heap_upper &&
      !observation::State.live && !observation::State.blocks;
  report["definition_reserve_coverage"]={{"pass",reservePass},{"rows",reserveInput.rows},
      {"reserve_rows",reserveInput.reserve_rows},{"copied_heap_upper",reserveInput.copied_heap_upper},
      {"source_supported",reserveInput.supported},{"source_overflow",reserveInput.overflow},
      {"actual_orphan_publication",orphanOutput},{"upper",reserveBound.requested_heap_upper},
      {"without_reserve_upper",noReserveBound.requested_heap_upper}};
  if(!reservePass)++failures;

  // The public runtime overlay can carry a legal hash policy outside the source profile.
  UBlockMergeRegistry infiniteSource;
  auto infiniteCache=std::make_shared<UPlaceholderTextureCache>(
      root/"infinite-hash-cache",16,glm::vec3(0.2f),8);
  infiniteSource.Rebuild({},infiniteCache,16);
  BlockDefinition infiniteDefinition;
  infiniteDefinition.Name="publication_infinite_dig_load";
  infiniteDefinition.DisplayName="Runtime block with an infinite dig-group load factor";
  infiniteDefinition.DigGroups.emplace("publication_group",3);
  infiniteDefinition.DigGroups.max_load_factor(std::numeric_limits<float>::infinity());
  infiniteSource.RegisterRuntimeBlock(infiniteDefinition,{});
  const auto infiniteFlush=infiniteSource.FlushRuntimeOverlay();
  const auto infiniteId=infiniteSource.LookupBlockName(infiniteDefinition.Name);
  const auto infiniteInput=InspectDefinitionPublication(infiniteSource);
  const auto infiniteBound=BoundDefinitionPublication(infiniteInput);
  UBlockDefinitionStorage infiniteOutput;
  infiniteSource.PopulateBlockDefinitionStorage(infiniteOutput);
  const auto publishedInfinite=infiniteOutput.GetCatalogSnapshot();
  const auto infiniteRow=publishedInfinite->ById.find(infiniteId);
  const bool infinitePolicyPreserved=infiniteRow!=publishedInfinite->ById.end() &&
      std::isinf(infiniteRow->second.DigGroups.max_load_factor()) &&
      infiniteRow->second.DigGroups.max_load_factor()>0.0f;
  const bool infinitePayloadPreserved=infiniteRow!=publishedInfinite->ById.end() &&
      infiniteRow->second.Name==infiniteDefinition.Name &&
      infiniteRow->second.DisplayName==infiniteDefinition.DisplayName &&
      infiniteRow->second.DigGroups==infiniteDefinition.DigGroups;
  const auto infiniteTag=publishedInfinite->RetainedPublicationSourceUpper();
  const bool infinitePass=infiniteId!=BLOCK_AIR && infiniteFlush.PatchedDescriptors.size()==1 &&
      infiniteFlush.PatchedDescriptors.front().Id==infiniteId &&
      infinitePolicyPreserved && infinitePayloadPreserved && infiniteInput.reserve_rows==1 &&
      !infiniteInput.supported && !infiniteInput.overflow && !infiniteBound.supported && infiniteTag==0;
  report["definition_infinite_hash_profile"]={{"pass",infinitePass},
      {"source_supported",infiniteInput.supported},{"source_overflow",infiniteInput.overflow},
      {"source_rows",infiniteInput.rows},{"reserve_rows",infiniteInput.reserve_rows},
      {"hash_policy_preserved",infinitePolicyPreserved},{"payload_preserved",infinitePayloadPreserved},
      {"published_tag",infiniteTag}};
  if(!infinitePass)++failures;
  // A real OS directory error preserves the target too;localized source bound.
  const auto errorRoot=root/"bad_directory";fs::create_directories(errorRoot/"textures");{std::ofstream file(errorRoot/"textures/blocks");file<<"regular file";}
  ResourcePackManifest bad;bad.Id="bad";bad.Root=errorRoot;UBlockMergeRegistry errorMerge;errorMerge.Rebuild({bad},nullptr,16);
  std::optional<std::filesystem::filesystem_error> firstError;UTextureBaseStorage errorTarget;Prior(errorTarget);
  try{errorMerge.PopulateTextureBaseStorage(errorTarget);}catch(const fs::filesystem_error &e){firstError=e;}
  bool fsPreserved=bool(firstError);size_t errorPeak=0,errorUpper=0;
  if(firstError){const auto error=BoundCatalogFilesystemErrorSource({64,firstError->code().message().size(),firstError->path1().native().size(),firstError->path2().native().size()});
    auto d=TextureDomain({bad},nullptr);d.extra_filesystem_diagnostic_upper=error.new_request_upper;errorUpper=BoundTexturePublication(d).requested_heap_upper;
    for(bool additive:{false,true}){const auto before=Textures(errorTarget);bool threw=false;
      {observation::Scope scope;try{if(additive)errorMerge.RegisterMissingTextureStems(errorTarget,needed);else errorMerge.PopulateTextureBaseStorage(errorTarget);}catch(const fs::filesystem_error &){threw=true;}}
      errorPeak=std::max(errorPeak,observation::State.peak);fsPreserved=fsPreserved && threw && Textures(errorTarget)==before && !observation::State.live && !observation::State.blocks && observation::State.peak<=errorUpper;
    }}
  if(!fsPreserved)++failures;report["filesystem_error"]={{"pass",fsPreserved},{"peak",errorPeak},{"upper",errorUpper}};
  std::optional<UTextureBaseStorage> escaped;escaped.emplace();{observation::Scope scope;merge->PopulateTextureBaseStorage(*escaped);}
  merge.reset();cache.reset();packs.clear();const bool owns=Textures(*escaped)==expected;escaped.reset();if(!owns || observation::State.live || observation::State.blocks)++failures;
  const auto hugeDef=BoundDefinitionPublication({SIZE_MAX,SIZE_MAX,true,false});TexturePublicationDomain huge;huge.png_rows=huge.max_path_units=huge.id_max_bytes=SIZE_MAX;
  const auto hugeTexture=BoundTexturePublication(huge);if(!hugeDef.overflow || !hugeTexture.overflow)++failures;
  bool negative=true;for(auto upper:{BoundDefinitionPublication({0,0,true,false}).requested_heap_upper,BoundTexturePublication({}).requested_heap_upper}){
    {observation::Scope scope;auto *extra=::operator new(upper+1);::operator delete(extra);}negative=negative && observation::State.peak>upper && !observation::State.live;
  }if(!negative)++failures;
  report["pixel_golden"]=golden;report["all_present_zero_allocations"]=presentNoAlloc;report["prepared_commit_zero_allocations"]=noAllocCommit;report["texture_output_outlives_sources"]=owns;
  report["texture_refusal_and_retry_cases"]=texturePrefixes;report["definition_refusal_and_retry_cases"]=definitionPrefixes;report["overflow_rejected"]=hugeDef.overflow && hugeTexture.overflow;report["negative_controls"]=negative;
  report["failed_cases"]=failures;report["status"]=failures?"FAIL":"PASS";
  report["scope"]="Actual staged definition/texture publication,stable default MSVC filesystem profile plus real localized OS directory error. Prior/escaped targets separate;no concurrent texture RCU claim,OS/CRT/GPU/process cap or full C05 composition acceptance. PNG markers prove registration only;pixel oracle comes from real cached RGBA files/golden.";
  if(path){std::ofstream out(path);out<<report.dump(2)<<'\n';}std::cout<<report.dump()<<std::endl;return failures?1:0;
}
} // namespace merge_publication_fixture
