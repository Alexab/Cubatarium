#pragma once
#include "Core/UiPump.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Test/OrdinaryNewObservation.h"
#include "Diagnostics/MemoryAccounting/MergeRebuildOperationSource.h"
#include "Diagnostics/MemoryAccounting/MergePendingBlockSource.h"
#include "Diagnostics/MemoryAccounting/ResourceBlockLoadOperationSource.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace cutum::merge_rebuild_load_pending_fixture
{
using Json=nlohmann::json;
namespace fs=std::filesystem;
inline Json Source(const MergeOperationPhaseAdmission &a)
{
  return {{"stage",static_cast<int>(a.stage)},{"current_m",a.current_m},{"input_extra",a.input_extra},{"sorted",a.sorted},
    {"prior_array",a.prior_array},{"prior_children",a.prior_children},{"prior_names",a.prior_names},
    {"path_units",a.path_units},{"filesystem_source",a.filesystem_source},{"stream_source",a.stream_source},
    {"loaded_array",a.loaded_array},{"loaded_children",a.loaded_children},{"json_source",a.json_source},
    {"incoming_source",a.incoming_source},{"append_additional",a.append_additional},{"read_bytes",a.read_bytes},
    {"local_compound",a.local_compound},{"compound",a.compound},{"cache_domain",a.cache_domain},{"supported",a.supported},{"overflow",a.overflow}};
}
inline Json Receipt(const MergeRebuildOperationReceipt &r)
{
  return {{"coverage",r.coverage},{"manifest_peak",r.manifest_peak},{"load_pending_peak",r.load_pending_peak},
    {"map_rows_peak",r.map_rows_peak},{"definitions_peak",r.definitions_peak},{"overrides_peak",r.overrides_peak},
    {"atlas_peak",r.atlas_peak},{"cache_entry_peak",r.cache_entry_peak},
    {"runtime_peak",r.runtime_peak},{"ids_peak",r.ids_peak},
    {"prefix_peak",r.prefix_peak},{"prefix_supported",r.prefix_supported},{"prefix_qualified",r.QualifiedPrefix()},
    {"overflow",r.overflow},{"whole_upper",r.whole_upper},{"whole_supported",r.whole_supported},
    {"complete",r.complete},{"whole_qualified",r.Qualified()}};
}
struct Probe
{
  struct Stat {size_t before_count{},after_count{},max_prefix{},max_peak{},max_difference{};MergeOperationPhaseAdmission first,last;};
  std::array<Stat,5> stats{};
  size_t active_before{},active_attempts{},denied_before{},denied_after{},denied_attempts{};
  MergeOperationPhaseAdmission active;
  bool open{},all_supported{true},bounds_hold{true},deny{},denial_applied{},denial_finished{},denial_success{};
  MergeOperationPhase deny_stage{};
  static void Before(void *ctx,const MergeOperationPhaseAdmission &a) noexcept
  {
    auto &p=*static_cast<Probe *>(ctx);const auto i=static_cast<size_t>(a.stage);
    if(i>=p.stats.size())return; // This fixture observes its original five loader/Pending stages.
    auto &s=p.stats[i];if(!s.before_count)s.first=a;++s.before_count;s.last=a;s.max_prefix=std::max(s.max_prefix,a.read_bytes);
    p.all_supported=p.all_supported&&a.supported&&!a.overflow;
    std::lock_guard lock(observation::StateMutex);
    if(!p.open||p.active.stage!=a.stage){p.active_before=observation::State.live;p.active_attempts=observation::State.attempts;observation::State.peak=p.active_before;}
    p.active=a;p.open=true;
    if(p.deny&&!p.denial_applied&&a.stage==p.deny_stage&&a.supported&&
        (a.stage!=MergeOperationPhase::JsonWindow||a.read_bytes))
    {observation::State.fail_after=observation::State.attempts;p.denial_applied=true;p.denied_before=observation::State.live;p.denied_attempts=observation::State.attempts;}
  }
  static void After(void *ctx,const MergeOperationPhaseAdmission &a,bool success) noexcept
  {
    auto &p=*static_cast<Probe *>(ctx);const auto i=static_cast<size_t>(a.stage);
    if(i>=p.stats.size())return;
    std::lock_guard lock(observation::StateMutex);
    if(i<p.stats.size()){
      auto &s=p.stats[i];++s.after_count;s.max_peak=std::max(s.max_peak,observation::State.peak);
      s.max_difference=std::max(s.max_difference,observation::State.peak-p.active_before);
      p.bounds_hold=p.bounds_hold&&a.supported&&observation::State.peak<=a.compound;
    }
    if(p.denial_applied&&!p.denial_finished){p.denial_finished=true;p.denial_success=success;p.denied_after=observation::State.live;p.denied_attempts=observation::State.attempts-p.denied_attempts;}
    observation::State.fail_after=SIZE_MAX;p.open=false;
  }
  Json Rows() const
  {
    Json out=Json::array();for(size_t i=0;i<stats.size();++i){const auto &s=stats[i];out.push_back({{"stage",i},
      {"before_count",s.before_count},{"after_count",s.after_count},{"max_prefix",s.max_prefix},{"max_observed_peak",s.max_peak},
      {"max_observed_difference",s.max_difference},{"first",Source(s.first)},{"last",Source(s.last)}});}return out;
  }
};
struct PayloadInspector
{
  const std::string &wide;size_t rows{};bool correct{true};
  template<class T> void Vector(const T &) noexcept {} template<class T> void Map(const T &) noexcept {}
  template<class T> void Text(const T &) noexcept {} template<class T> void Manifest(const T &) noexcept {}
  template<class T> void Descriptor(const T &) noexcept {} template<class T> void Placeholder(const T &) noexcept {}
  void Definition(const BlockDefinition &d) noexcept
  {
    ++rows;
    if(d.Name=="row0")correct=correct&&d.DisplayName==wide;
    else if(d.Name!="row1"&&d.Name!="row2")correct=false;
  }
};
inline bool Payload(const UBlockMergeRegistry &owner,const std::string &wide)
{
  PayloadInspector inspect{wide};owner.InspectStorage(inspect);
  const auto &descs=owner.GetCubeDescriptors();bool good=inspect.correct&&inspect.rows==3&&descs.size()==3;
  for(const auto &row:descs){good=good&&row.Id>=kPackBlockIdMin+941&&row.Id<=kPackBlockIdMin+943;
    for(const auto &stem:row.Stems)good=good&&stem=="textures/default";}
  return good;
}
inline bool Qualified(const MergeRebuildOperationReceipt &r)
{return r.coverage==MergeRebuildOperationReceipt::ImplementedPrefix&&r.prefix_supported&&!r.overflow&&r.QualifiedPrefix()==r.prefix_peak&&r.prefix_peak>0&&
  r.load_pending_peak>0&&r.prefix_peak==std::max({r.manifest_peak,r.load_pending_peak,r.map_rows_peak,r.definitions_peak,r.overrides_peak,r.atlas_peak,r.runtime_peak,r.ids_peak})&&
  r.whole_supported&&r.complete&&r.whole_upper>=r.prefix_peak&&r.Qualified()==r.whole_upper;}
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path output(reportPath);if(fs::exists(output))return 1;
  Json report={{"schema","merge-rebuild-load-pending-operation-source.v5"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool okay,const char *label){report["checks"].push_back({{"check",label},{"passed",okay}});if(!okay){++failures;if(!report.contains("first_failure"))report["first_failure"]=label;}};
  try{
    const auto root=output.parent_path()/(output.stem().string()+"-owned-files");if(fs::exists(root))throw std::runtime_error("fresh source directory required");
    std::vector<ResourcePackManifest> packs(3);for(size_t i=0;i<packs.size();++i){packs[i].Id="pack"+std::to_string(i);packs[i].Root=root/std::to_string(i);packs[i].EffectivePriority=static_cast<int>(i);}
    const std::string wide=std::string(5000,'d')+"\xc3\xa9";size_t physical=0,logical=0;
    for(size_t i=0;i<3;++i){const size_t pack=i<2?0:1;const auto dir=packs[pack].Root/"blocks";fs::create_directories(dir);
      const auto name="row"+std::to_string(i);const auto text=Json{{"name",name},{"displayName",i?name:wide},{"id",kPackBlockIdMin+941+i},
        {"types",Json::array({"solid"})},{"textures",Json::array({"textures/default","textures/default","textures/default","textures/default","textures/default","textures/default"})}}.dump();
      std::ofstream file(dir/(name+".json"),std::ios::binary);file<<text<<"\r\n";file.close();if(!file)throw std::runtime_error("author source file failed");physical+=text.size()+2;logical+=text.size()+1;
    }
    UBlockingWorkPump::Clear();UBlockMergeRegistry ordinary;MergeRebuildOperationReceipt ordinarySource;ordinary.Rebuild(packs,nullptr,16,nullptr,&ordinarySource);
    const bool ordinaryKnown=ordinary.GetMutableSourceCertificate().known;check(Payload(ordinary,wide),"ordinary null-observer loader preserves exact three-row payload");
    Probe normal;MergeRebuildOperationReceipt source;const MergeOperationPhaseObserver observer{&normal,Probe::Before,Probe::After};
    bool normalPayload=false,normalKnown=false,retired=true;size_t bytes=0;
    {observation::Scope epoch;UBlockMergeRegistry owner;owner.Rebuild(packs,nullptr,16,nullptr,&source,nullptr,&observer);
      normalPayload=Payload(owner,wide);normalKnown=owner.GetMutableSourceCertificate().known;bytes=owner.GetBlockFileSource().logical_bytes;}
    auto end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
    check(normalPayload,"witnessed loader preserves exact three-row payload");
    bool declared=ordinaryKnown&&normalKnown&&Qualified(ordinarySource)&&Qualified(source)&&normal.all_supported&&normal.bounds_hold&&retired&&bytes==logical;
    for(const auto &s:normal.stats)declared=declared&&s.before_count&&s.after_count;
    declared=declared&&normal.stats[0].before_count==3&&normal.stats[1].before_count==7&&normal.stats[1].after_count==3&&
      normal.stats[1].max_prefix>CatalogJsonReadWindow::Capacity&&normal.stats[2].before_count==3&&normal.stats[3].before_count==3&&normal.stats[4].before_count==3;
    check(declared,"same-call scan window conversion append and parent feeds qualify within implemented families255");
    report["ordinary_known_without_observer"]=ordinaryKnown;report["witnessed_known"]=normalKnown;
    report["normal"]=normal.Rows();report["normal_source"]=Receipt(source);report["logical_source_bytes"]=bytes;report["authored_logical_bytes"]=logical;report["authored_physical_bytes"]=physical;
    report["layout"]={{"M",sizeof(UBlockMergeRegistry)},{"pending_observer",sizeof(MergePendingSourceObserver)},
      {"operation_receipt",sizeof(MergeRebuildOperationReceipt)},{"phase_admission",sizeof(MergeOperationPhaseAdmission)},
      {"read_window_stack",sizeof(CatalogJsonReadWindow)},{"read_window_capacity",CatalogJsonReadWindow::Capacity},
      {"load_admission",sizeof(ResourceBlockLoadOperationAdmission)},{"load_consumer",sizeof(ResourceBlockLoadOperationConsumer)}};
    if(declared){
      Json denials=Json::array();bool deniedOkay=true;
      for(auto stage:{MergeOperationPhase::JsonWindow,MergeOperationPhase::ParentAppend}){
        Probe deny;deny.deny=true;deny.deny_stage=stage;const MergeOperationPhaseObserver deniedObserver{&deny,Probe::Before,Probe::After};
        MergeRebuildOperationReceipt denied;bool threw=false,unknown=false;
        {observation::Scope epoch;UBlockMergeRegistry owner;try{owner.Rebuild(packs,nullptr,16,nullptr,&denied,nullptr,&deniedObserver);}catch(const std::bad_alloc &){threw=true;unknown=!owner.GetMutableSourceCertificate().known;}}
        end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
        const bool current=threw&&unknown&&deny.denial_applied&&deny.denial_finished&&!deny.denial_success&&deny.denied_attempts==1&&end.refusals==1&&deny.denied_after<=deny.denied_before&&
          !(denied.coverage&MergeRebuildOperationReceipt::LoadPending)&&!denied.QualifiedPrefix()&&!denied.Qualified()&&retired;
        deniedOkay=deniedOkay&&current&&(stage!=MergeOperationPhase::ParentAppend||deny.denied_before==deny.denied_after);
        denials.push_back({{"stage",static_cast<int>(stage)},{"passed",current},{"refusal_requests",end.refusals},{"target_attempts",deny.denied_attempts},
          {"before_live",deny.denied_before},{"after_live",deny.denied_after},{"source",Receipt(denied)},{"rows",deny.Rows()}});
      }
      check(deniedOkay,"first real parser and parent allocations refuse once and retire all local owners");report["refusals"]=denials;
      UBlockMergeRegistry retry;MergeRebuildOperationReceipt retrySource;retry.Rebuild(packs,nullptr,16,nullptr,&retrySource);
      check(Payload(retry,wide)&&retry.GetMutableSourceCertificate().known&&Qualified(retrySource),"fresh exact retry restores payload and implemented prefix only");
      UBlockMergeRegistry bad;BlockDefinition d;d.Name="unsupported_load_entry";d.DigGroups.max_load_factor(.5f);bad.RegisterRuntimeBlock(d,{});
      MergeRebuildOperationReceipt unsupported;bad.Rebuild(packs,nullptr,16,nullptr,&unsupported);
      check(!bad.GetMutableSourceCertificate().known&&!unsupported.QualifiedPrefix()&&!unsupported.Qualified()&&!(unsupported.coverage&MergeRebuildOperationReceipt::LoadPending),"unsupported current entry never becomes qualified from successful parsing or final census");report["unsupported_source"]=Receipt(unsupported);
      const auto overflow=CatalogJsonReadWindow::Bound(SIZE_MAX,CatalogJsonKind::ResourceBlocks);
      NameStorageEnvelope sum{SIZE_MAX,true,false};NameStorageAdd(sum,1);
      check(overflow.overflow&&sum.overflow&&!sum.supported,"JSON window and composed prefix overflow remain unsupported without huge allocations");
      check(retired,"all isolated loader and parent epochs retire every observed request");
    }
  }catch(const std::exception &error){report["exception"]=error.what();check(false,"fixture completed");}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_LOAD_PENDING_WITH_WHOLE_SOURCE";
  report["scope"]="IIa regression slice observes the original five loader/Pending stages. Current mask255 includes all8 families;whole requires actual final commit. Original phase checks retained;other ownership/provider obligations remain open.";
  std::ofstream file(output,std::ios::binary);file<<report.dump(2)<<'\n';file.close();return !file||failures?1:0;
}
} // namespace cutum::merge_rebuild_load_pending_fixture
