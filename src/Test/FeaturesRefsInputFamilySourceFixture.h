#pragma once
#include "Test/CatalogInputFamilySourceFixture.h"
#include "Diagnostics/MemoryAccounting/FeaturesRefsRetainedSource.h"
#include <thread>
namespace cutum::features_refs_input_source_fixture
{
using Json=nlohmann::json;namespace fs=std::filesystem;namespace prior=catalog_input_family_source_fixture;
struct Pair
{
  CatalogInputSourcePublication<ObjectFeatureConfig> features;
  CatalogInputSourcePublication<WorldGenRefsCatalog> refs;
  void Retire() {features.root.reset();features.source={};refs.root.reset();refs.source={};}
};
inline std::string Name(size_t i) {return "rule_"+std::to_string(i)+"_"+std::string(33,'n');}
inline std::string Slot(size_t i) {return "slot_"+std::to_string(i)+"_"+std::string(33,'s');}
inline Json Features(size_t n)
{
  Json rows=Json::array();for(size_t i=0;i<n;++i){Json r={{"object",Name(i)},{"biomes",Json::array({"plains",std::string(47,'b')})},{"sub_biomes",Json::array({"woodland"})}};
    if(i%4==1){r["mode"]="procedural_tree";r["tree_profile"]={{"trunk_block",std::string(65,'t')},{"leaves_block",std::string(67,'l')}};}
    if(i%4==2){r["mode"]="procedural_shrub";r["shrub_profile"]={{"stem_block",std::string(65,'s')},{"leaves_block",std::string(67,'l')},{"accent_block",std::string(69,'a')}};}
    if(i%4==3){r["mode"]="scatter_blocks";r["block"]=std::string(71,'c');}rows.push_back(r);}
  Json root;for(const char *pool:{"vegetation","ground_cover","decoration","structures"})root[pool]=rows;
  root["cave_features"]=Json::array({{{"biome","lush_caves"},{"kind","moss_patch"},{"block",std::string(81,'m')}}});return root;
}
inline Json Refs(size_t n)
{
  Json slots=Json::object();for(size_t i=0;i<n;++i){if(i%2)slots[Slot(i)]=Json::object();else slots[Slot(i)]={{"block_names",Json::array({std::string(73,'b'),"stone",42})},{"fallback_slot",std::string(75,'f')}};}
  slots["ignored"]=42;return Json{{"slots",slots}};
}
inline Pair Compile(const Json &f,const Json &r)
{Pair out;out.features.root=CompileObjectFeatureCatalog(f,&out.features.source);out.refs.root=CompileWorldGenRefsCatalog(r,&out.refs.source);return out;}
inline Pair Active() {return {UObjectFeatureConfigStorage::GetInputSourceSnapshot(),UWorldGenRefs::GetInputSourceSnapshot()};}
inline bool Payload(const Pair &p,size_t n,size_t nr)
{
  if(!p.features.root||!p.refs.root||p.refs.root->size()!=nr)return false;
  for(const auto *v:{&p.features.root->Vegetation,&p.features.root->GroundCover,&p.features.root->Decoration,&p.features.root->Structures}){
    if(v->size()!=n)return false;for(size_t i=0;i<n;++i){const auto &r=(*v)[i];if(r.BiomeKeys!=std::vector<std::string>{"plains",std::string(47,'b')}||r.Biomes.size()!=1||r.SubBiomes.size()!=1)return false;
      if(i%4!=3&&r.ObjectName!=Name(i))return false;if(i%4==1&&(r.Tree.TrunkBlock!=std::string(65,'t')||r.Tree.LeavesBlock!=std::string(67,'l')))return false;
      if(i%4==2&&(r.Shrub.StemBlock!=std::string(65,'s')||r.Shrub.LeavesBlock!=std::string(67,'l')||r.Shrub.AccentBlock!=std::string(69,'a')))return false;if(i%4==3&&r.Scatter.BlockName!=std::string(71,'c'))return false;}}
  if(p.features.root->CaveFeatures.size()!=1||p.features.root->CaveFeatures[0].BlockName!=std::string(81,'m'))return false;
  for(size_t i=0;i<nr;++i){const auto &r=p.refs.root->at(Slot(i));if(i%2){if(r.BlockNames!=std::vector<std::string>{Slot(i)}||!r.FallbackSlot.empty())return false;}
    else if(r.BlockNames!=std::vector<std::string>{std::string(73,'b'),"stone"}||r.FallbackSlot!=std::string(75,'f'))return false;}
  const auto diag=p.features.root->Diagnostics.Snapshot();return diag&&diag->RuleCount()==n;
}
inline void Write(const fs::path &path,const Json &data) {fs::create_directories(path.parent_path());std::ofstream out(path,std::ios::binary);out<<data.dump()<<'\n';out.close();if(!out)throw std::runtime_error("write FeaturesRefs fixture");}
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path output(reportPath);if(fs::exists(output))return 1;
  Json report={{"schema","features-refs-input-source.v1"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool good,const char *label){report["checks"].push_back({{"check",label},{"passed",good}});if(!good){++failures;if(!report.contains("first_failure"))report["first_failure"]=label;}};
  try
  {
    const auto path=output.parent_path()/(output.stem().string()+"-owned-files");if(fs::exists(path))throw std::runtime_error("fresh FeaturesRefs root required");UBlockingWorkPump::Clear();
    auto defaults=Active();auto defaultProfile=ReadFeaturesRefsInputFamily(defaults.features,defaults.refs);const bool defaultKnown=defaultProfile.Current().supported;
    const auto f=Features(4),r=Refs(4);Write(path/"features.json",f);Write(path/"refs.json",r);
    if(!UObjectFeatureConfigStorage::LoadFromFile(path/"features.json")||!UWorldGenRefs::LoadFromFile(path/"refs.json"))throw std::runtime_error("ordinary source publication failed");
    auto ordinary=Active();check(Payload(ordinary,4,4),"ordinary FeaturesRefs publications preserve exact rule and slot semantics");
    auto m=prior::Prepare(path/"merge");auto merge=ReadBlockMergeInputFamily(m.root);CatalogInputVersionSource profile;CatalogSourcedInputProfiles frame;RetainedCatalogEnvelope source;observation::Counts metadata;bool retired=true;
    {observation::Scope epoch;profile=ReadFeaturesRefsInputFamily(ordinary.features,ordinary.refs);source=profile.Current();frame.Add(CatalogInputFamily::BlockMerge,merge);if(source.supported)frame.Add(CatalogInputFamily::FeaturesRefs,profile);metadata=observation::Snapshot();}
    check(Payload(ordinary,4,4),"witnessed FeaturesRefs publications preserve exact rule and slot semantics");
    const auto family=source.supported?2u:0u;const bool declared=family==2&&frame.CurrentFamilies()==6&&metadata.attempts==0;
    check(declared,"actual same-call feature and refs births supply family2 alongside BlockMerge4 only");report["normal_source"]=prior::Envelope(source);report["feature_family_mask"]=family;report["combined_actual_mask"]=frame.CurrentFamilies();
    report["layout"]={{"M",sizeof(UBlockMergeRegistry)},{"cache",sizeof(UPlaceholderTextureCache)},{"operation_receipt",sizeof(MergeRebuildOperationReceipt)},{"version_source",sizeof(CatalogInputVersionSource)},{"source_frame",sizeof(CatalogSourcedInputProfiles)},{"birth_record",sizeof(ImmutableCatalogInputSource)},{"features",sizeof(ObjectFeatureConfig)},{"refs",sizeof(WorldGenRefsCatalog)},{"diagnostic",sizeof(ObjectFeatureDiagnosticCatalog)},
      {"feature_publication_inline",UObjectFeatureConfigStorage::InputSourcePublicationInlineBytes()},{"refs_publication_inline",UWorldGenRefs::InputSourcePublicationInlineBytes()}};
    if(declared)
    {
      auto pair=Pair{};CatalogInputVersionSource direct;observation::Counts built;
      {observation::Scope epoch;pair=Compile(f,r);direct=ReadFeaturesRefsInputFamily(pair.features,pair.refs);built=observation::Snapshot();}
      const auto a=pair.features.source.ReadFor(pair.features.root,ImmutableCatalogInputSource::Kind::Features),b=pair.refs.source.ReadFor(pair.refs.root,ImmutableCatalogInputSource::Kind::Refs),d=pair.features.root->Diagnostics.Snapshot()->InputSourcePayload();const auto live=direct.Current();
      const size_t shells=sizeof(std::_Ref_count_obj2<ObjectFeatureConfig>)+sizeof(std::_Ref_count_obj2<WorldGenRefsCatalog>)+sizeof(std::_Ref_count_obj2<ObjectFeatureDiagnosticCatalog>);
      const bool dataBound=Payload(pair,4,4)&&live.supported&&live.requested_heap_upper==a.requested+b.requested+d.requested&&built.live<=live.requested_heap_upper+shells;
      report["constructed"]={{"features_body",a.requested},{"refs_body",b.requested},{"diagnostic_body",d.requested},{"live_observed",built.live},{"default_factory_shared_requests",shells},{"source",prior::Envelope(live)}};pair.Retire();direct={};auto end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
      check(dataBound,"preadoption body and current diagnostic payload bound live constructed data once");
      Write(path/"features-new.json",Features(5));UObjectFeatureConfigStorage::LoadFromFile(path/"features-new.json");auto newFeature=Active();auto featureProfile=ReadFeaturesRefsInputFamily(newFeature.features,newFeature.refs);
      const bool oldFeatures=Payload(ordinary,4,4)&&Payload(newFeature,5,4)&&profile.Current().supported&&featureProfile.Current().supported&&profile.ObjectIdentity()!=featureProfile.ObjectIdentity();
      Write(path/"refs-new.json",Refs(5));UWorldGenRefs::LoadFromFile(path/"refs-new.json");auto newBoth=Active();auto bothProfile=ReadFeaturesRefsInputFamily(newBoth.features,newBoth.refs);
      const bool oldRefs=Payload(newFeature,5,4)&&Payload(newBoth,5,5)&&featureProfile.Current().supported&&bothProfile.Current().supported&&featureProfile.PeerObjectIdentity()!=bothProfile.PeerObjectIdentity();
      check(oldFeatures&&oldRefs,"old and new independent publication roots keep their own valid source versions");report["old_new"]={{"feature",oldFeatures},{"refs",oldRefs}};
      const auto oldStamp=profile.Stamp();auto diag=ordinary.features.root->Diagnostics.Get(ordinary.features.root->Decoration);ObjectFeatureRuleCounters counter;counter.evaluated=1;diag->Accumulate(&counter,1);(void)diag->MarkMissing(0);const bool numeric=profile.Current().supported&&profile.Stamp()==oldStamp;
      std::vector<ObjectFeatureRule> replacement(7);(void)ordinary.features.root->Diagnostics.Get(replacement);auto freshChild=ReadFeaturesRefsInputFamily(ordinary.features,ordinary.refs);const bool replaced=!profile.Current().supported&&freshChild.Current().supported&&freshChild.Stamp().child_revision!=oldStamp.child_revision;
      check(numeric&&replaced,"diagnostic numeric updates preserve source and replacement invalidates only captured child version");report["diagnostic_controls"]={{"numeric",numeric},{"replacement",replaced},{"before",prior::Stamp(oldStamp)},{"after",prior::Stamp(freshChild.Stamp())}};
      auto copied=ordinary;copied.features.root=std::make_shared<ObjectFeatureConfig>(*ordinary.features.root);const bool copyBad=!ReadFeaturesRefsInputFamily(copied.features,copied.refs).Current().supported;
      auto swapped=ordinary;swapped.features.source=newBoth.features.source;const bool swapBad=!ReadFeaturesRefsInputFamily(swapped.features,swapped.refs).Current().supported;
      auto control=ordinary;control.refs.root=std::shared_ptr<const WorldGenRefsCatalog>(ordinary.refs.root.get(),[](const WorldGenRefsCatalog *){});const bool controlBad=!ReadFeaturesRefsInputFamily(control.features,control.refs).Current().supported;
      auto wrong=freshChild.Stamp();++wrong.revision;const bool versionBad=!freshChild.Current(wrong).supported;check(copyBad&&swapBad&&controlBad&&versionBad,"unfed copies swapped birth records wrong root controls and wrong expected versions refuse");report["unknown_controls"]={{"unfed_copy",copyBad},{"swapped_record",swapBad},{"wrong_control",controlBad},{"wrong_version",versionBad}};
      CatalogSourcedInputProfiles aliases;aliases.Add(CatalogInputFamily::FeaturesRefs,freshChild);const bool alias=aliases.Add(CatalogInputFamily::FeaturesRefs,freshChild)==CatalogSourcedInputProfiles::Result::Alias&&aliases.CurrentFamilies()==2;auto changed=ordinary;changed.refs=newBoth.refs;auto changedProfile=ReadFeaturesRefsInputFamily(changed.features,changed.refs);
      const bool peer=aliases.Add(CatalogInputFamily::FeaturesRefs,changedProfile)==CatalogSourcedInputProfiles::Result::Rejected&&aliases.CurrentFamilies()==0;check(alias&&peer,"exact pair aliases deduplicate and a changed peer pair cannot overwrite one selected family");
      Json refusals=Json::array();bool deniedAll=true,retryAll=true;size_t enabledFeature=0,enabledRefs=0,disabledFeature=0,disabledRefs=0;
      for(int kind=0;kind<2;++kind){size_t attempts=0;ImmutableCatalogInputSource out;std::shared_ptr<const ObjectFeatureConfig> fp;std::shared_ptr<const WorldGenRefsCatalog> rp;
        {observation::Scope epoch;if(kind==0)fp=CompileObjectFeatureCatalog(f,&out);else rp=CompileWorldGenRefsCatalog(r,&out);attempts=observation::Snapshot().attempts;}
        fp.reset();rp.reset();out={};end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
        const auto activeBefore=Active();out=kind==0?activeBefore.features.source:activeBefore.refs.source;bool threw=false,cleared=false;
        {observation::Scope epoch(attempts?attempts-1:0);try{if(kind==0)fp=CompileObjectFeatureCatalog(f,&out);else rp=CompileWorldGenRefsCatalog(r,&out);}catch(const std::bad_alloc &){threw=true;}
          cleared=kind==0?!out.ReadFor(activeBefore.features.root,ImmutableCatalogInputSource::Kind::Features).supported:!out.ReadFor(activeBefore.refs.root,ImmutableCatalogInputSource::Kind::Refs).supported;}
        fp.reset();rp.reset();out={};end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;const auto activeAfter=Active();const bool preserved=activeBefore.features.root==activeAfter.features.root&&activeBefore.refs.root==activeAfter.refs.root&&ReadFeaturesRefsInputFamily(activeAfter.features,activeAfter.refs).Current().supported;
        const bool refused=attempts>0&&threw&&cleared&&preserved&&end.refusals==1&&!end.live&&!end.blocks;deniedAll=deniedAll&&refused;
        {observation::Scope epoch;if(kind==0)fp=CompileObjectFeatureCatalog(f,&out);else rp=CompileWorldGenRefsCatalog(r,&out);}
        const bool retry=kind==0?out.ReadFor(fp,ImmutableCatalogInputSource::Kind::Features).supported:out.ReadFor(rp,ImmutableCatalogInputSource::Kind::Refs).supported;retryAll=retryAll&&retry;
        fp.reset();rp.reset();out={};end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
        if(kind==0)enabledFeature=attempts;else enabledRefs=attempts;refusals.push_back({{"kind",kind},{"actual_attempts",attempts},{"offset",attempts?attempts-1:0},{"passed",refused},{"output_cleared",cleared},{"active_preserved",preserved},{"retry",retry}});}
      check(deniedAll,"real late feature and refs construction refusals clear output source and preserve prior publication");check(retryAll,"fresh exact retries restore both private birth sources and full payload");report["refusals"]=refusals;
      auto wideF=Features(129),wideR=Refs(257);Pair wide;CatalogInputVersionSource wideProfile;observation::Counts wideCount;
      {observation::Scope epoch;wide=Compile(wideF,wideR);wideProfile=ReadFeaturesRefsInputFamily(wide.features,wide.refs);wideCount=observation::Snapshot();}
      const bool wideGood=Payload(wide,129,257)&&wideProfile.Current().supported&&wideCount.live<=wideProfile.Current().requested_heap_upper+shells;report["wide"]={{"passed",wideGood},{"features",129},{"refs",257},{"live_observed",wideCount.live},{"source",prior::Envelope(wideProfile.Current())}};wide.Retire();wideProfile={};end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
      check(defaultKnown&&wideGood,"default empty births and wide129 feature257 refs growth retain actual capacities");
      CatalogOwnerProfileBinding legacy;for(size_t i=0;i<static_cast<size_t>(CatalogOwnerRow::Count);++i)legacy.Cover(static_cast<CatalogOwnerRow>(i));for(size_t i=0;i<9;++i)legacy.Supply(static_cast<CatalogInputFamily>(i),freshChild.Current());legacy.runtime_history_known=true;const auto counts=BoundCatalogOwnerSource(catalog_composition_fixture::OwnerCountProfile());
      CatalogSourcedInputProfiles partial;partial.Add(CatalogInputFamily::BlockMerge,merge);partial.Add(CatalogInputFamily::FeaturesRefs,freshChild);const auto bound=BindSourcedCatalogOwnerProfiles(counts,legacy,partial,freshChild.Current(),0);check(partial.CurrentFamilies()==6&&!bound.supported&&!bound.requested_heap_upper,"missing7 actual families cannot be replaced by legacy supplied profiles");report["binding"]={{"actual_mask",partial.CurrentFamilies()},{"all",511},{"supported",bound.supported},{"upper",bound.requested_heap_upper}};
      const auto overflow=ComposeBlockMergeInputPayload(SIZE_MAX,1,true,false);check(overflow.overflow&&!overflow.supported,"source composition overflow refuses without a huge allocation");
      {observation::Scope epoch;auto unused=CompileObjectFeatureCatalog(f);disabledFeature=observation::Snapshot().attempts;}
      end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
      {observation::Scope epoch;auto unused=CompileWorldGenRefsCatalog(r);disabledRefs=observation::Snapshot().attempts;}
      end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;observation::Counts noRequests;bool known=false;
      {observation::Scope epoch(0);const auto inputs=Active();auto captured=ReadFeaturesRefsInputFamily(inputs.features,inputs.refs);known=captured.Current().supported;noRequests=observation::Snapshot();}
      end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;check(known&&noRequests.attempts==0&&enabledFeature==disabledFeature&&enabledRefs==disabledRefs,"capture validation and metadata publication add zero ordinary requests");report["metadata"]={{"attempts",noRequests.attempts},{"enabled_feature",enabledFeature},{"disabled_feature",disabledFeature},{"enabled_refs",enabledRefs},{"disabled_refs",disabledRefs}};
      check(retired,"all isolated constructor and metadata epochs retire every observed request");m.Retire();
    }
  }catch(const std::exception &error){report["exception"]=error.what();check(false,"fixture completed");}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_SCOPED_FEATURES_REFS_INPUT_SOURCE_OTHERS_OPEN";
  report["scope"]="Actual FeaturesRefs pair and diagnostic child plus accepted BlockMerge:6/511,2/9 families. Missing7,A02,A03/A04/E12 and original full S0-S6 remain OPEN.";
  std::ofstream out(output,std::ios::binary);out<<report.dump(2)<<'\n';out.close();return !out||failures?1:0;
}
} // namespace cutum::features_refs_input_source_fixture
