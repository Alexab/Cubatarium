#pragma once
#include "Test/MergeRebuildAtlasSourceFixture.h"
#include "Diagnostics/MemoryAccounting/MergeTailOperationSource.h"
#include <set>
namespace cutum::merge_rebuild_runtime_ids_fixture
{
using Json=nlohmann::json;namespace fs=std::filesystem;namespace prior=merge_rebuild_load_pending_fixture;
inline Json Admission(const MergeTailAdmission &a)
{return {{"step",int(a.step)},{"current_m",a.current_m},{"input_extra",a.input_extra},{"sorted",a.sorted},{"cache_domain",a.cache_domain},
  {"missing_live",a.missing_live},{"descriptor_live",a.descriptor_live},{"additional",a.additional},{"local",a.local_compound},{"compound",a.compound},
  {"rows_before",a.rows_before},{"bindings_before",a.bindings_before},{"missing_count",a.missing_count},{"missing_capacity",a.missing_capacity},{"id",a.id},
  {"runtime_expected",a.runtime_expected},{"runtime_visited",a.runtime_visited},{"runtime_attempted",a.runtime_attempted},{"runtime_committed",a.runtime_committed},{"id_committed",a.id_committed},
  {"supported",a.supported},{"overflow",a.overflow}};}
struct Probe
{
  struct Stat {size_t before{},after{},peak{},requests{},first_requests{};MergeTailAdmission first,last;};std::array<Stat,9> stats{};
  size_t attempts{},offset{},denied_attempts{};bool supported{true},bounds{true},deny{},applied{},finished{},denial_success{};MergeTailStep target{};
  static void Before(void *ctx,const MergeTailAdmission &a) noexcept
  {
    auto &p=*static_cast<Probe *>(ctx);auto &s=p.stats[size_t(a.step)];if(!s.before)s.first=a;++s.before;s.last=a;p.supported=p.supported&&a.supported&&!a.overflow;
    std::lock_guard lock(observation::StateMutex);p.attempts=observation::State.attempts;observation::State.peak=observation::State.live;
    if(p.deny&&!p.applied&&a.step==p.target&&a.supported&&a.additional){p.applied=true;p.denied_attempts=observation::State.attempts;observation::State.fail_after=observation::State.attempts+p.offset;}
  }
  static void After(void *ctx,const MergeTailAdmission &a,bool success) noexcept
  {
    auto &p=*static_cast<Probe *>(ctx);auto &s=p.stats[size_t(a.step)];s.last=a;++s.after;
    std::lock_guard lock(observation::StateMutex);const auto requests=observation::State.attempts-p.attempts;
    s.peak=std::max(s.peak,observation::State.peak);s.requests+=requests;if(s.after==1)s.first_requests=requests;
    p.bounds=p.bounds&&a.supported&&observation::State.peak<=a.compound;
    if(p.applied&&!p.finished){p.finished=true;p.denial_success=success;p.denied_attempts=observation::State.attempts-p.denied_attempts;}
    observation::State.fail_after=SIZE_MAX;
  }
  Json Rows() const
  {Json rows=Json::array();for(size_t i=0;i<stats.size();++i){const auto &s=stats[i];rows.push_back({{"step",i},{"before_count",s.before},{"after_count",s.after},{"max_observed_peak",s.peak},{"requests",s.requests},{"first_requests",s.first_requests},{"first",Admission(s.first)},{"last",Admission(s.last)}});}return rows;}
};
struct Scene
{
  std::unique_ptr<UBlockMergeRegistry> owner;
  std::vector<ResourcePackManifest> packs;
  std::vector<std::pair<std::string,BlockId>> expected;
  size_t runtime{},published{},missing{},rows{};bool duplicate{};
};
inline std::string Name(size_t i) {return "tail_"+std::to_string(i)+"_"+std::string(24,'n');}
inline std::string Stem() {return "external/"+std::string(24,'s');}
inline Scene Prepare(const fs::path &root,int mode)
{
  Scene s;s.owner=std::make_unique<UBlockMergeRegistry>();
  size_t packCount=mode==0||mode==4?0:mode==9?70:2;
  if(packCount){s.packs.resize(1);auto &p=s.packs[0];p.Id="tail_owner_"+std::string(18,'p');p.Root=root/"pack";fs::create_directories(p.Root/"blocks");}
  for(size_t i=0;i<packCount;++i)
  {
    BlockId id=BlockId(100+i);if(mode==2)id=0;if(mode==3)id=100;if(mode==8)id=i==0?kPackBlockIdMax:0;
    std::array<std::string,6> stems;stems.fill(Stem());
    Json row={{"name",Name(i)},{"id",id},{"types",Json::array({"solid"})},{"textures",stems}};
    if(!id)row.erase("id"); // Missing stable ID is accepted; explicit ID0 is rejected by the loader.
    std::ofstream out(s.packs[0].Root/"blocks"/(std::to_string(i)+".json"),std::ios::binary);out<<row.dump()<<'\n';out.close();if(!out)throw std::runtime_error("write tail fixture");
    if(mode!=8||i==0)s.expected.emplace_back(Name(i),mode==2?BlockId(1+i):id);
  }
  s.duplicate=mode==3;s.missing=mode==2?2:mode==3||mode==8?1:0;
  if(mode==4||mode==5||mode==6)
  {
    s.runtime=mode==4?2:1;s.published=mode==5?0:s.runtime;
    for(size_t i=0;i<s.runtime;++i){BlockDefinition d;d.Name=Name(mode==5?0:100+i);d.DisplayName=std::string(32,'d');d.Types={std::string(24,'t')};d.DigGroups.emplace(std::string(24,'g'),1);
      std::array<std::string,6> stems;stems.fill(Stem());s.owner->RegisterRuntimeBlock(d,stems);if(mode!=5)s.expected.emplace_back(d.Name,0);}
  }
  s.rows=packCount+s.published;
  if(mode==7)s.owner->Rebuild(s.packs,nullptr,16);
  return s;
}
inline bool Payload(const Scene &s)
{
  const auto &rows=s.owner->GetCubeDescriptors();const auto &bindings=s.owner->GetNameToId();
  if(rows.size()!=s.expected.size()||bindings.size()!=s.expected.size())return false;
  std::set<BlockId> ids;size_t runtime=0;
  for(const auto &row:rows){const auto expected=std::find_if(s.expected.begin(),s.expected.end(),[&](const auto &e){return e.first==row.Name;});
    if(expected==s.expected.end()||!ids.insert(row.Id).second)return false;
    const auto binding=bindings.find(row.Name);if(binding==bindings.end()||binding->second!=row.Id||!s.owner->HasBlockId(row.Id))return false;
    if(s.duplicate){if(row.Id!=100&&row.Id!=101)return false;}
    else if(expected->second){if(row.Id!=expected->second)return false;}
    else {if(row.Id<kRuntimeBlockIdMin||row.Id>=kRuntimeBlockIdMin+s.published)return false;++runtime;}
    for(const auto &stem:row.Stems)if(stem!=Stem())return false;
  }
  return s.duplicate?ids==std::set<BlockId>{100,101}:runtime==s.published;
}
inline bool Qualified(const MergeRebuildOperationReceipt &r)
{return r.coverage==255&&r.prefix_supported&&!r.overflow&&r.runtime_peak>0&&r.ids_peak>0&&r.QualifiedPrefix()==r.prefix_peak&&
  r.prefix_peak==std::max({r.manifest_peak,r.load_pending_peak,r.map_rows_peak,r.definitions_peak,r.overrides_peak,r.atlas_peak,r.runtime_peak,r.ids_peak})&&
  r.whole_supported&&r.complete&&r.whole_upper>=r.prefix_peak&&r.Qualified()==r.whole_upper;}
inline bool RuntimeCounts(const Scene &s,const Probe &p)
{
  const auto &a=p.stats[size_t(MergeTailStep::IdsClear)].first;
  return a.runtime_expected==s.runtime&&a.runtime_visited==s.runtime&&a.runtime_attempted==s.published&&a.runtime_committed==s.published&&
    p.stats[size_t(MergeTailStep::RuntimeRow)].before==s.published&&a.rows_before==s.rows;
}
inline bool IdCounts(const Scene &s,const Probe &p)
{
  const auto &a=p.stats[size_t(MergeTailStep::IdsFinish)].first;
  return a.id_committed==s.expected.size()&&a.bindings_before==s.expected.size()&&a.missing_count==s.missing&&a.missing_capacity>=s.missing&&
    p.stats[size_t(MergeTailStep::BindingPublish)].before==s.expected.size()&&p.stats[size_t(MergeTailStep::MissingAppend)].before==s.missing&&
    p.stats[size_t(MergeTailStep::MissingSort)].before==1&&p.stats[size_t(MergeTailStep::MissingSort)].requests==0;
}
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path output(reportPath);if(fs::exists(output))return 1;
  Json report={{"schema","merge-rebuild-runtime-ids-operation-source.v2"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool good,const char *label){report["checks"].push_back({{"check",label},{"passed",good}});if(!good){++failures;if(!report.contains("first_failure"))report["first_failure"]=label;}};
  try
  {
    const auto root=output.parent_path()/(output.stem().string()+"-owned-files");if(fs::exists(root))throw std::runtime_error("fresh tail root required");UBlockingWorkPump::Clear();
    {UPlaceholderTextureCache warm(root/"warm-provider",16,glm::vec3(.2f));(void)warm.GetOrCreateStem("warm",0,16);}
    auto ordinary=Prepare(root/"ordinary",1);MergeRebuildOperationReceipt ordinarySource;ordinary.owner->Rebuild(ordinary.packs,nullptr,16,nullptr,&ordinarySource);
    const bool ordinaryKnown=ordinary.owner->GetMutableSourceCertificate().known;check(Payload(ordinary),"ordinary null-observer runtime and IDs preserve exact binding policy");ordinary.owner.reset();
    auto scene=Prepare(root/"normal",1);Probe normal;const MergeTailObserver observer{&normal,Probe::Before,Probe::After};MergeRebuildOperationReceipt source;bool normalPayload=false,normalKnown=false,retired=true;
    {observation::Scope epoch;scene.owner->Rebuild(scene.packs,nullptr,16,nullptr,&source,nullptr,nullptr,nullptr,&observer);normalPayload=Payload(scene);normalKnown=scene.owner->GetMutableSourceCertificate().known;}
    scene.owner.reset();auto end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
    check(normalPayload,"witnessed runtime and IDs preserve exact binding policy");
    const bool declared=ordinaryKnown&&normalKnown&&Qualified(ordinarySource)&&Qualified(source)&&normal.supported&&retired;
    check(declared,"actual remaining producer declarations qualify implemented families255 only");
    report["normal"]=normal.Rows();report["normal_source"]=prior::Receipt(source);report["ordinary_source"]=prior::Receipt(ordinarySource);report["ordinary_known_without_observer"]=ordinaryKnown;report["witnessed_known"]=normalKnown;
    report["layout"]={{"M",sizeof(UBlockMergeRegistry)},{"operation_receipt",sizeof(MergeRebuildOperationReceipt)},{"generic_admission",sizeof(MergeOperationPhaseAdmission)},{"manifest_admission",sizeof(MergeManifestAdmission)},{"tail_admission",sizeof(MergeTailAdmission)},{"tail_observer",sizeof(MergeTailObserver)}};
    if(declared)
    {
      bool bounded=normal.bounds,runtimeCounts=true,idCounts=true,scenes=true;Json cases=Json::array();
      const std::array<const char*,10> names{{"empty_catalog","stable_pack_ids","fallback_missing_ids","duplicate_stable_ids","runtime_only","runtime_shadowed_by_pack","mixed_pack_runtime","warm_rebuild","fallback_exhaustion","descriptor_rehash_growth70"}};
      for(int mode=0;mode<10;++mode)
      {
        auto current=Prepare(root/("s"+std::to_string(mode)),mode);Probe p;const MergeTailObserver watch{&p,Probe::Before,Probe::After};MergeRebuildOperationReceipt receipt;bool payload=false,known=false;
        {observation::Scope epoch;current.owner->Rebuild(current.packs,nullptr,16,nullptr,&receipt,nullptr,nullptr,nullptr,&watch);payload=Payload(current);known=current.owner->GetMutableSourceCertificate().known;}
        const bool rt=RuntimeCounts(current,p),ids=IdCounts(current,p);const bool good=payload&&known&&Qualified(receipt)&&p.supported&&rt&&ids;
        bounded=bounded&&p.bounds;runtimeCounts=runtimeCounts&&rt;idCounts=idCounts&&ids;scenes=scenes&&good;
        cases.push_back({{"id",names[size_t(mode)]},{"passed",good},{"payload",payload},{"known",known},{"runtime_counts",rt},{"id_counts",ids},{"source",prior::Receipt(receipt)},{"rows",p.Rows()}});
        current.owner.reset();end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
      }
      report["cases"]=cases;check(bounded,"all runtime descriptor publication and fallback live phases dominate observed requests");
      check(runtimeCounts,"runtime visited skipped and published counts match actual input and map results");check(idCounts,"ID maps descriptor rows and fallback list have exact finite publication outcomes");
      check(scenes,"all ten finite scenes preserve normal semantics including rehash and exhaustion policy");
      Json denials=Json::array();const auto publications=normal.stats[size_t(MergeTailStep::BindingPublish)].first_requests;bool deniedAll=publications>0&&publications<=16;report["first_publication_requests"]=publications;
      std::vector<std::pair<MergeTailStep,size_t>> targets{{MergeTailStep::RuntimeRow,0},{MergeTailStep::DescriptorCopy,0},{MergeTailStep::MissingAppend,0}};
      if(deniedAll)for(size_t i=0;i<publications;++i)targets.emplace_back(MergeTailStep::BindingPublish,i);
      for(const auto &target:targets)
      {
        const auto step=target.first;const auto offset=target.second;const int mode=step==MergeTailStep::RuntimeRow?4:step==MergeTailStep::MissingAppend?2:1;const auto suffix=std::to_string(int(step))+"-"+std::to_string(offset);
        auto denied=Prepare(root/("d"+suffix),mode);Probe p;p.deny=true;p.target=step;p.offset=offset;const MergeTailObserver watch{&p,Probe::Before,Probe::After};MergeRebuildOperationReceipt receipt;bool threw=false,unknown=false,rollback=true;
        {observation::Scope epoch;try{denied.owner->Rebuild(denied.packs,nullptr,16,nullptr,&receipt,nullptr,nullptr,nullptr,&watch);}catch(const std::bad_alloc &){threw=true;}unknown=!denied.owner->GetMutableSourceCertificate().known;
          if(step==MergeTailStep::BindingPublish)rollback=denied.owner->GetNameToId().empty()&&denied.owner->GetCubeDescriptors().empty()&&!denied.owner->HasBlockId(BlockId(p.stats[size_t(step)].first.id));}
        denied.owner.reset();end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
        const bool refused=threw&&unknown&&rollback&&p.applied&&p.finished&&!p.denial_success&&p.denied_attempts==offset+1&&end.refusals==1&&!receipt.QualifiedPrefix()&&!receipt.Qualified()&&!end.live&&!end.blocks;
        auto retry=Prepare(root/("r"+suffix),mode);MergeRebuildOperationReceipt retried;retry.owner->Rebuild(retry.packs,nullptr,16,nullptr,&retried);const bool retryGood=Payload(retry)&&retry.owner->GetMutableSourceCertificate().known&&Qualified(retried);retry.owner.reset();
        deniedAll=deniedAll&&refused&&retryGood;denials.push_back({{"step",int(step)},{"offset",offset},{"passed",refused&&retryGood},{"refusal_requests",end.refusals},{"target_attempts",p.denied_attempts},{"unknown",unknown},{"publication_rollback",rollback},{"retry",retryGood},{"source",prior::Receipt(receipt)},{"rows",p.Rows()}});
      }
      report["refusals"]=denials;check(deniedAll,"real runtime descriptor fallback and every first-publication allocation refuse then retry exactly");
      UBlockMergeRegistry bad;BlockDefinition d;d.Name="unsupported_tail_entry";d.DigGroups.max_load_factor(.5f);bad.RegisterRuntimeBlock(d,{});auto inputs=Prepare(root/"unknown",1);MergeRebuildOperationReceipt unknown;bad.Rebuild(inputs.packs,nullptr,16,nullptr,&unknown);
      NameStorageEnvelope sum{SIZE_MAX,true,false};NameStorageAdd(sum,1);
      check(!bad.GetMutableSourceCertificate().known&&!unknown.QualifiedPrefix()&&!unknown.Qualified()&&sum.overflow&&!sum.supported,"unknown entry and checked source overflow never qualify through completed output or census");report["unsupported_source"]=prior::Receipt(unknown);
      check(retired,"all isolated runtime and binding epochs retire every observed request");
    }
  }
  catch(const std::exception &error){report["exception"]=error.what();check(false,"fixture completed");}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_RUNTIME_IDS_WITH_WHOLE_SOURCE";
  report["scope"]="RuntimeOverlay and IDs regression slice,implemented255/255;whole requires actual final commit. Other cards and stage exits remain OPEN.";
  std::ofstream out(output,std::ios::binary);out<<report.dump(2)<<'\n';out.close();return !out||failures?1:0;
}
} // namespace cutum::merge_rebuild_runtime_ids_fixture
