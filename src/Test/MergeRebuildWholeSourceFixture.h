#pragma once
#include "Test/MergeRebuildRuntimeIdsSourceFixture.h"
#include "Test/MergeRebuildManifestSourceFixture.h"
namespace cutum::merge_rebuild_whole_fixture
{
using Json=nlohmann::json;namespace fs=std::filesystem;namespace tail=merge_rebuild_runtime_ids_fixture;namespace atlas=merge_rebuild_atlas_fixture;namespace prior=merge_rebuild_load_pending_fixture;
struct Probe
{
  struct Stat {size_t before{},after{},maximum{};};std::array<Stat,33> stats{};
  const MergeRebuildOperationReceipt *receipt{};size_t target{},offset{},attempts{};bool supported{true},no_early_whole{true},deny{},applied{},finished{},denial_success{};
  void Before(size_t slot,bool known,size_t bound,bool allocating) noexcept
  {
    auto &s=stats[slot];++s.before;s.maximum=std::max(s.maximum,bound);supported=supported&&known;no_early_whole=no_early_whole&&receipt&&!receipt->Qualified();
    if(deny&&!applied&&slot==target&&known&&allocating){std::lock_guard lock(observation::StateMutex);attempts=observation::State.attempts;observation::State.fail_after=attempts+offset;applied=true;}
  }
  void After(size_t slot,bool success) noexcept
  {
    ++stats[slot].after;no_early_whole=no_early_whole&&receipt&&!receipt->Qualified();
    if(applied&&!finished&&slot==target){std::lock_guard lock(observation::StateMutex);attempts=observation::State.attempts-attempts;observation::State.fail_after=SIZE_MAX;finished=true;denial_success=success;}
  }
  static void MB(void *c,const MergeManifestAdmission &a) noexcept {static_cast<Probe *>(c)->Before(size_t(a.phase),a.supported&&!a.overflow,a.compound,a.additional>0);}
  static void MA(void *c,const MergeManifestAdmission &a,bool ok) noexcept {static_cast<Probe *>(c)->After(size_t(a.phase),ok);}
  static void PB(void *c,const MergeOperationPhaseAdmission &a) noexcept {static_cast<Probe *>(c)->Before(2+size_t(a.stage),a.supported&&!a.overflow,a.compound,a.append_additional>0||a.incoming_source>0);}
  static void PA(void *c,const MergeOperationPhaseAdmission &a,bool ok) noexcept {static_cast<Probe *>(c)->After(2+size_t(a.stage),ok);}
  static void AB(void *c,const MergeAtlasAdmission &a) noexcept {static_cast<Probe *>(c)->Before(14+size_t(a.step),a.supported&&!a.overflow,a.compound,a.additional>0);}
  static void AA(void *c,const MergeAtlasAdmission &a,bool ok) noexcept {static_cast<Probe *>(c)->After(14+size_t(a.step),ok);}
  static void TB(void *c,const MergeTailAdmission &a) noexcept {static_cast<Probe *>(c)->Before(24+size_t(a.step),a.supported&&!a.overflow,a.compound,a.additional>0);}
  static void TA(void *c,const MergeTailAdmission &a,bool ok) noexcept {static_cast<Probe *>(c)->After(24+size_t(a.step),ok);}
  Json Rows() const {Json rows=Json::array();for(size_t i=0;i<stats.size();++i)rows.push_back({{"slot",i},{"before",stats[i].before},{"after",stats[i].after},{"maximum_admission",stats[i].maximum}});return rows;}
};
struct Scene
{
  tail::Scene t;atlas::Scene a;bool is_atlas{},rich{},alias{};
  UBlockMergeRegistry &Owner() {return is_atlas?*a.owner:*t.owner;}
  const std::vector<ResourcePackManifest> &Packs() const {return is_atlas?a.packs:t.packs;}
  std::shared_ptr<UPlaceholderTextureCache> Cache() const {return is_atlas?a.cache:nullptr;}
  void Retire() {t.owner.reset();a.owner.reset();a.cache.reset();}
};
inline std::string JsonStem() {return "external/json/"+std::string(120,'j');}
inline std::string YamlStem() {return "external/yaml/"+std::string(110,'y');}
inline Scene Prepare(const fs::path &root,int mode)
{
  Scene s;s.is_atlas=mode==1||mode==6;s.rich=mode==1;s.alias=mode==3;
  if(s.is_atlas){s.a=atlas::Prepare(root,mode==1?8:6);
    if(s.rich){std::ofstream j(s.a.packs[0].Root/"texture_overrides.json",std::ios::binary);j<<Json{{s.a.name,Json{{"stem",JsonStem()},{"faces",Json::array({"top"})}}}}.dump()<<'\n';j.close();if(!j)throw std::runtime_error("write whole JSON");
      fs::create_directories(s.a.packs[1].Root);std::ofstream y(s.a.packs[1].Root/"texture_overrides.yaml",std::ios::binary);y<<s.a.name<<":\n faces: [bottom]\n stem: "<<YamlStem()<<'\n';y.close();if(!y)throw std::runtime_error("write whole YAML");}}
  else {s.t=tail::Prepare(root,mode==0?0:mode==2?7:mode==4?3:mode==5?5:1);if(s.alias)s.Owner().Rebuild(s.Packs(),nullptr,16);}
  return s;
}
inline bool Payload(Scene &s)
{
  if(!s.is_atlas)return tail::Payload(s.t);if(!s.rich)return atlas::Payload(s.a);
  const auto &rows=s.Owner().GetCubeDescriptors();if(rows.size()!=2)return false;size_t seen=0;
  for(const auto &row:rows){if(row.Name==s.a.name){if(row.Id!=kPackBlockIdMin+941)return false;for(int f=0;f<6;++f){const auto expected=f==4?JsonStem():f==5?YamlStem():atlas::Placeholder(s.a.name,f);if(row.Stems[size_t(f)]!=expected)return false;}++seen;}
    else if(row.Name=="runtime_subject"){if(row.Id!=kRuntimeBlockIdMin)return false;for(const auto &stem:row.Stems)if(stem!="external/runtime")return false;}else return false;}
  return seen==1;
}
inline void Rebuild(Scene &s,MergeRebuildOperationReceipt &receipt,Probe *probe=nullptr)
{
  merge_rebuild_manifest_fixture::Inspector borrow;if(s.alias)s.Owner().InspectStorage(borrow);
  if(s.alias&&!borrow.actual)throw std::runtime_error("whole alias unavailable");
  const MergeManifestObserver m{probe,Probe::MB,Probe::MA};const MergeOperationPhaseObserver p{probe,Probe::PB,Probe::PA};
  const MergeAtlasObserver a{probe,Probe::AB,Probe::AA};const MergeTailObserver t{probe,Probe::TB,Probe::TA};if(probe)probe->receipt=&receipt;
  s.Owner().Rebuild(s.alias?*borrow.actual:s.Packs(),s.Cache(),16,nullptr,&receipt,probe?&m:nullptr,probe?&p:nullptr,probe?&a:nullptr,probe?&t:nullptr);
}
inline bool Qualified(const MergeRebuildOperationReceipt &r)
{return tail::Qualified(r)&&r.Qualified()==r.whole_upper&&r.whole_upper==r.prefix_peak;}
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path output(reportPath);if(fs::exists(output))return 1;
  Json report={{"schema","merge-rebuild-whole-operation-source.v1"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool good,const char *label){report["checks"].push_back({{"check",label},{"passed",good}});if(!good){++failures;if(!report.contains("first_failure"))report["first_failure"]=label;}};
  try
  {
    const auto root=output.parent_path()/(output.stem().string()+"-owned-files");if(fs::exists(root))throw std::runtime_error("fresh whole root required");UBlockingWorkPump::Clear();
    {UPlaceholderTextureCache warm(root/"warm-provider",16,glm::vec3(.2f));(void)warm.GetOrCreateStem("warm",0,16);}
    auto ordinary=Prepare(root/"ordinary",1);MergeRebuildOperationReceipt ordinarySource;Rebuild(ordinary,ordinarySource);const bool ordinaryKnown=ordinary.Owner().GetMutableSourceCertificate().known;
    check(Payload(ordinary),"ordinary null-observer whole operation preserves exact catalog semantics");ordinary.Retire();
    auto scene=Prepare(root/"normal",1);Probe normal;MergeRebuildOperationReceipt source;bool normalPayload=false,normalKnown=false,retired=true;observation::Counts measured;
    {observation::Scope epoch;Rebuild(scene,source,&normal);measured=observation::Snapshot();normalPayload=Payload(scene);normalKnown=scene.Owner().GetMutableSourceCertificate().known;}
    scene.Retire();auto end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
    check(normalPayload,"witnessed full operation preserves exact catalog semantics");
    const bool declared=ordinaryKnown&&normalKnown&&Qualified(ordinarySource)&&Qualified(source)&&normal.supported&&normal.no_early_whole&&retired;
    check(declared,"actual complete producer qualifies all8 families and whole operation only after commit");
    report["normal_source"]=prior::Receipt(source);report["ordinary_source"]=prior::Receipt(ordinarySource);report["normal"]=normal.Rows();report["observed_epoch_peak"]=measured.peak;
    report["ordinary_known_without_observer"]=ordinaryKnown;report["witnessed_known"]=normalKnown;report["no_early_whole"]=normal.no_early_whole;
    report["layout"]={{"M",sizeof(UBlockMergeRegistry)},{"operation_receipt",sizeof(MergeRebuildOperationReceipt)},{"generic_admission",sizeof(MergeOperationPhaseAdmission)},{"manifest_admission",sizeof(MergeManifestAdmission)},{"tail_admission",sizeof(MergeTailAdmission)},{"tail_observer",sizeof(MergeTailObserver)}};
    if(declared)
    {
      bool bounded=measured.peak<=source.Qualified();Json cases=Json::array();const std::array<const char *,7> names{{"empty","rich_json_yaml_runtime_placeholder","warm_capacity","active_manifest_alias","duplicate_fallback","runtime_skip","old_cache_swap"}};
      for(int mode=0;mode<7;++mode){auto current=Prepare(root/("s"+std::to_string(mode)),mode);Probe p;MergeRebuildOperationReceipt receipt;bool payload=false,known=false;observation::Counts count;
        {observation::Scope epoch;Rebuild(current,receipt,&p);count=observation::Snapshot();payload=Payload(current);known=current.Owner().GetMutableSourceCertificate().known;}
        const bool good=payload&&known&&Qualified(receipt)&&p.supported&&p.no_early_whole&&count.peak<=receipt.Qualified()&&(mode!=3||receipt.input_alias&&receipt.input_extra==0);
        bounded=bounded&&good;cases.push_back({{"id",names[size_t(mode)]},{"passed",good},{"observed_epoch_peak",count.peak},{"no_early_whole",p.no_early_whole},{"input_alias",receipt.input_alias},{"input_extra",receipt.input_extra},{"source",prior::Receipt(receipt)},{"rows",p.Rows()}});current.Retire();end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;}
      report["scenes"]=cases;check(bounded,"same-call phase overlaps and final live owners dominate whole observed epoch");
      auto unknown=Prepare(root/"unknown",1);BlockDefinition d;d.Name="unsupported_whole_entry";d.DigGroups.max_load_factor(.5f);unknown.Owner().RegisterRuntimeBlock(d,{});MergeRebuildOperationReceipt unsupported;Rebuild(unknown,unsupported);const bool unknownKnown=unknown.Owner().GetMutableSourceCertificate().known;
      const auto &unknownNames=unknown.Owner().GetNameToId();const bool unknownGood=!unknownKnown&&!unsupported.QualifiedPrefix()&&!unsupported.Qualified()&&unknownNames.size()==3&&unknownNames.count(d.Name)&&unknownNames.count(unknown.a.name)&&unknownNames.count("runtime_subject");unknown.Retire();
      auto callback=Prepare(root/"callback",1);size_t calls=0;UBlockingWorkPump::Install([&](const char *,float){++calls;},0);MergeRebuildOperationReceipt callbackSource;try{Rebuild(callback,callbackSource);}catch(...){UBlockingWorkPump::Clear();throw;}const bool installed=UBlockingWorkPump::HasInstalledHandler();UBlockingWorkPump::Clear();
      const bool callbackGood=installed&&calls==4&&Payload(callback)&&callback.Owner().GetMutableSourceCertificate().known&&callbackSource.QualifiedPrefix()>0&&!callbackSource.Qualified()&&!callbackSource.whole_supported&&!callbackSource.complete&&!callbackSource.whole_upper;callback.Retire();
      report["unsupported_source"]=prior::Receipt(unsupported);report["unsupported_entry_known"]=unknownKnown;report["callback_source"]=prior::Receipt(callbackSource);report["actual_callback_calls"]=calls;report["callback_semantics"]=callbackGood;
      check(unknownGood&&callbackGood,"unknown entry and installed callback sources remain whole unqualified with semantics preserved");
      const auto overflow=ComposeMergeWholeFinal(SIZE_MAX,1,1,1,true,false),unsupportedFinal=ComposeMergeWholeFinal(1,1,1,1,false,false);bool gates=overflow.overflow&&!overflow.supported&&!unsupportedFinal.supported;
      for(uint32_t bit=1;bit<=128;bit<<=1){auto r=source;r.coverage&=~bit;gates=gates&&!r.Qualified();}
      auto r=source;r.overflow=true;gates=gates&&!r.Qualified();r=source;r.complete=false;gates=gates&&!r.Qualified();r=source;r.prefix_supported=false;gates=gates&&!r.Qualified();r=source;r.whole_upper=r.prefix_peak-1;gates=gates&&!r.Qualified();
      report["overflow_final"]={{"requested",overflow.requested},{"supported",overflow.supported},{"overflow",overflow.overflow}};report["missing_family_refusal_count"]=8;
      check(gates,"whole composition overflow and missing family gates refuse without huge allocations");
      Json denials=Json::array();bool deniedAll=true,retryAll=true;const std::array<size_t,7> targets{{0,6,7,13,23,25,28}};
      for(const auto target:targets){const auto suffix=std::to_string(target);const int mode=target==28?4:1;auto denied=Prepare(root/("d"+suffix),mode);Probe p;p.deny=true;p.target=target;p.offset=target==28?4:0;MergeRebuildOperationReceipt receipt;bool threw=false,unknownM=false;
        {observation::Scope epoch;try{Rebuild(denied,receipt,&p);}catch(const std::bad_alloc &){threw=true;}unknownM=!denied.Owner().GetMutableSourceCertificate().known;}
        denied.Retire();end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;const bool refused=threw&&unknownM&&p.applied&&p.finished&&!p.denial_success&&p.attempts==p.offset+1&&end.refusals==1&&!receipt.Qualified()&&!receipt.complete&&!receipt.whole_supported&&!receipt.whole_upper&&!end.live&&!end.blocks;
        auto retry=Prepare(root/("r"+suffix),mode);MergeRebuildOperationReceipt retried;bool payload=false,known=false;observation::Counts count;
        {observation::Scope epoch;Rebuild(retry,retried);count=observation::Snapshot();payload=Payload(retry);known=retry.Owner().GetMutableSourceCertificate().known;}
        const bool retryGood=payload&&known&&Qualified(retried)&&count.peak<=retried.Qualified();retry.Retire();const auto after=observation::Snapshot();retired=retired&&!after.live&&!after.blocks;
        deniedAll=deniedAll&&refused;retryAll=retryAll&&retryGood;denials.push_back({{"slot",target},{"offset",p.offset},{"passed",refused},{"target_attempts",p.attempts},{"refusal_requests",end.refusals},{"unknown",unknownM},{"source",prior::Receipt(receipt)},{"retry",retryGood},{"retry_observed_peak",count.peak},{"retry_source",prior::Receipt(retried)}});}
      report["refusals"]=denials;check(deniedAll,"selected real phase refusals leave whole0 and unknown mutable source");check(retryAll,"fresh exact retries restore whole source and payload");
      check(retired,"all isolated complete operation epochs retire every observed request");
    }
  }catch(const std::exception &error){UBlockingWorkPump::Clear();report["exception"]=error.what();check(false,"fixture completed");}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_WHOLE_OPERATION_PAYLOAD_SOURCE";
  report["scope"]="All8 ordinary same-call Rebuild payload-operation families. Actual unknown entry,installed foreign callback and overflow remain unqualified. A02-A04 external objects/control/full admission and E12 provider domains remain required;no full S4 or S0-S6 closure.";
  std::ofstream out(output,std::ios::binary);out<<report.dump(2)<<'\n';out.close();return !out||failures?1:0;
}
} // namespace cutum::merge_rebuild_whole_fixture
