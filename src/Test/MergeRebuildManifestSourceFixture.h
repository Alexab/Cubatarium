#pragma once
#include "Core/UiPump.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Test/OrdinaryNewObservation.h"
#include "Diagnostics/MemoryAccounting/MergeRebuildOperationSource.h"
#include "Diagnostics/MemoryAccounting/MergePendingBlockSource.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <type_traits>

namespace cutum::merge_rebuild_manifest_fixture
{
using Json=nlohmann::json;
namespace fs=std::filesystem;
struct Inspector
{
  const std::vector<ResourcePackManifest> *expected{},*actual{};
  size_t count{};bool matches{true};
  template<class V> void Vector(const V &v) noexcept
  {if constexpr(std::is_same_v<typename V::value_type,ResourcePackManifest>)actual=&v;}
  template<class T> void Map(const T &) noexcept {}
  template<class T> void Text(const T &) noexcept {}
  template<class T> void Definition(const T &) noexcept {}
  template<class T> void Descriptor(const T &) noexcept {}
  template<class T> void Placeholder(const T &) noexcept {}
  void Manifest(const ResourcePackManifest &p) noexcept
  {
    if(!expected)return;
    if(count==expected->size()){matches=false;return;}
    const auto &q=(*expected)[count++];
    matches=matches&&p.Id==q.Id&&p.Name==q.Name&&p.License==q.License&&p.MinGameVersion==q.MinGameVersion&&
      p.Depends==q.Depends&&p.Conflicts==q.Conflicts&&p.Root==q.Root&&p.Version==q.Version&&p.PackFormat==q.PackFormat&&
      p.Priority==q.Priority&&p.Resolution==q.Resolution&&p.AllowResolutionMix==q.AllowResolutionMix&&p.Role==q.Role&&
      p.MergeMode==q.MergeMode&&p.EffectivePriority==q.EffectivePriority&&p.SelectionIndex==q.SelectionIndex;
  }
};
inline bool Payload(const UBlockMergeRegistry &owner,const std::vector<ResourcePackManifest> &input)
{Inspector inspect;inspect.expected=&input;owner.InspectStorage(inspect);return inspect.matches&&inspect.count==input.size()&&owner.GetCubeDescriptors().empty();}
struct Probe
{
  struct Event {MergeManifestAdmission source;size_t before{},after{},delta{},requests{};bool finished{},success{};};
  std::array<Event,2> events{};size_t count{};bool overflow{},deny{},denial_applied{};
  MergeManifestPhase deny_phase{};
  static void Before(void *ctx,const MergeManifestAdmission &a) noexcept
  {
    auto &p=*static_cast<Probe *>(ctx);
    if(p.count==p.events.size()){p.overflow=true;return;}
    auto &e=p.events[p.count++];e.source=a;
    std::lock_guard lock(observation::StateMutex);e.before=observation::State.live;e.requests=observation::State.attempts;
    observation::State.peak=e.before;
    if(p.deny&&a.phase==p.deny_phase&&a.supported&&a.additional){observation::State.fail_after=observation::State.attempts;p.denial_applied=true;}
  }
  static void After(void *ctx,const MergeManifestAdmission &,bool success) noexcept
  {
    auto &p=*static_cast<Probe *>(ctx);
    std::lock_guard lock(observation::StateMutex);
    if(!p.overflow&&p.count){auto &e=p.events[p.count-1];e.after=observation::State.live;e.delta=observation::State.peak-e.before;
      e.requests=observation::State.attempts-e.requests;e.finished=true;e.success=success;}
    observation::State.fail_after=SIZE_MAX;
  }
  Json Rows() const
  {
    Json out=Json::array();
    for(size_t i=0;i<count;++i){const auto &e=events[i];const auto &a=e.source;
      out.push_back({{"phase",static_cast<int>(a.phase)},{"entry_registry",a.entry_registry},{"input_manifests",a.input_manifests},
        {"input_extra",a.input_extra},{"old_active",a.old_active},{"active_retained",a.active_retained},{"additional",a.additional},
        {"compound",a.compound},{"cache_domain",a.cache_domain},{"input_alias",a.input_alias},{"supported",a.supported},{"overflow",a.overflow},
        {"before_live",e.before},{"after_live",e.after},{"observed_delta",e.delta},{"requests",e.requests},
        {"finished",e.finished},{"success",e.success}});}
    return out;
  }
};
inline Json Receipt(const MergeRebuildOperationReceipt &r)
{return {{"entry_registry",r.entry_registry},{"input_manifests",r.input_manifests},{"input_extra",r.input_extra},
  {"old_active",r.old_active},{"active_retained",r.active_retained},{"active_additional",r.active_additional},
  {"sorted_additional",r.sorted_additional},{"manifest_peak",r.manifest_peak},{"coverage",r.coverage},{"load_pending_peak",r.load_pending_peak},{"prefix_peak",r.prefix_peak},{"prefix_supported",r.prefix_supported},{"prefix_qualified",r.QualifiedPrefix()},
  {"atlas_peak",r.atlas_peak},{"cache_entry_peak",r.cache_entry_peak},
  {"runtime_peak",r.runtime_peak},{"ids_peak",r.ids_peak},
  {"manifest_supported",r.manifest_supported},{"overflow",r.overflow},{"whole_supported",r.whole_supported},
  {"complete",r.complete},{"whole_upper",r.whole_upper},{"whole_qualified",r.Qualified()},{"manifest_qualified",r.QualifiedManifest()}};}
inline bool Valid(const Probe &p,const MergeRebuildOperationReceipt &r,bool alias)
{
  if(p.count!=2||p.overflow||r.coverage!=MergeRebuildOperationReceipt::ImplementedPrefix||!r.QualifiedManifest()||
      !r.Qualified()||!r.complete||!r.whole_supported||r.whole_upper<r.prefix_peak||r.overflow||r.input_alias!=alias)return false;
  const auto &a=p.events[0],&s=p.events[1];
  return a.finished&&s.finished&&a.success&&s.success&&a.source.supported&&s.source.supported&&
    !a.source.overflow&&!s.source.overflow&&a.delta<=a.source.additional&&s.delta<=s.source.additional&&
    a.source.phase==MergeManifestPhase::ActiveAssignment&&s.source.phase==MergeManifestPhase::SortedCopy&&
    a.source.entry_registry==r.entry_registry&&a.source.old_active==r.old_active&&
    a.source.active_retained==r.active_retained&&s.source.active_retained==r.active_retained&&
    a.source.input_extra==r.input_extra&&s.source.input_extra==r.input_extra&&
    a.source.additional==r.active_additional&&s.source.additional==r.sorted_additional&&
    a.source.compound==r.entry_registry+r.input_extra+r.active_additional&&
    s.source.compound==r.entry_registry-r.old_active+r.active_retained+r.input_extra+r.sorted_additional&&
    r.manifest_peak==std::max(a.source.compound,s.source.compound)&&
    (alias?(r.input_extra==0&&a.source.additional==0&&a.delta==0):r.input_extra==r.input_manifests);
}
inline std::vector<ResourcePackManifest> Packs(const fs::path &root,bool warm)
{
  std::vector<ResourcePackManifest> out(warm?3:2);
  for(size_t i=0;i<out.size();++i){auto &p=out[i];p.Id=std::string(129+i,'i');p.Name=std::string(warm?129:4097,'n');
    p.License=std::string(warm?4097:17,'l');p.MinGameVersion=std::string(65,'v');p.Root=root/std::to_string(i);
    p.Depends={std::string(129,'d'),std::string(33,'e')};if(!warm)p.Depends.push_back(std::string(257,'f'));
    p.Conflicts={std::string(81,'c')};p.Version=7;p.PackFormat=3;p.Priority=11;p.Resolution=32;p.AllowResolutionMix=true;
    p.Role=WorldgenRole::Primary;p.MergeMode=PackMergeMode::Duplicate;p.EffectivePriority=static_cast<int>(out.size()-i);p.SelectionIndex=static_cast<int>(i+2);}
  return out;
}
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;
  const fs::path output(reportPath);if(fs::exists(output))return 1;
  Json report={{"schema","merge-rebuild-manifest-operation-source.v6"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool okay,const char *label){report["checks"].push_back({{"check",label},{"passed",okay}});
    if(!okay){++failures;if(!report.contains("first_failure"))report["first_failure"]=label;}};
  try{
    const auto root=output.parent_path()/(output.stem().string()+"-absent-manifest-input");if(fs::exists(root))throw std::runtime_error("fresh absent input root required");
    const auto input=Packs(root,false),wide=Packs(root,true);UBlockingWorkPump::Clear();
    UBlockMergeRegistry ordinary;ordinary.Rebuild(input,nullptr,16);
    const bool ordinaryKnown=ordinary.GetMutableSourceCertificate().known;
    check(Payload(ordinary,input),"ordinary null-observer Rebuild preserves every manifest field");
    Probe normal;MergeRebuildOperationReceipt source;const MergeManifestObserver observer{&normal,Probe::Before,Probe::After};
    bool normalPayload=false,normalKnown=false,retired=true;
    {observation::Scope epoch;UBlockMergeRegistry owner;owner.Rebuild(input,nullptr,16,nullptr,&source,&observer);
      normalPayload=Payload(owner,input);normalKnown=owner.GetMutableSourceCertificate().known;}
    auto end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
    check(normalPayload,"witnessed Rebuild preserves every manifest field");
    const bool declared=ordinaryKnown&&normalKnown&&Valid(normal,source,false)&&retired&&
      source.entry_registry==1256&&source.old_active==0&&normal.events[0].source.additional&&normal.events[1].source.additional;
    check(declared,"actual assignment and sorted copy consume prospective manifest declarations within whole qualification");
    report["ordinary_known_without_observer"]=ordinaryKnown;report["witnessed_known"]=normalKnown;
    report["normal"]=normal.Rows();report["normal_source"]=Receipt(source);
    report["layout"]={{"M",sizeof(UBlockMergeRegistry)},{"manifest",sizeof(ResourcePackManifest)},
      {"pending_observer",sizeof(MergePendingSourceObserver)},{"operation_receipt",sizeof(MergeRebuildOperationReceipt)},
      {"manifest_admission",sizeof(MergeManifestAdmission)}};
    if(declared){
      Probe warm;MergeRebuildOperationReceipt warmSource;const MergeManifestObserver wobs{&warm,Probe::Before,Probe::After};bool warmKnown=false,warmPayload=false;
      {observation::Scope epoch;UBlockMergeRegistry owner;owner.Rebuild(wide,nullptr,16);owner.Rebuild(input,nullptr,16,nullptr,&warmSource,&wobs);
        warmKnown=owner.GetMutableSourceCertificate().known;warmPayload=Payload(owner,input);}
      end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
      check(warmKnown&&warmPayload&&Valid(warm,warmSource,false)&&warmSource.old_active&&warmSource.active_additional&&retired,
        "warm assignment reuses retained capacity and declares only genuinely new requests");
      report["warm"]=warm.Rows();report["warm_source"]=Receipt(warmSource);
      Probe alias;MergeRebuildOperationReceipt aliasSource;const MergeManifestObserver aobs{&alias,Probe::Before,Probe::After};bool aliasKnown=false,aliasPayload=false;
      {observation::Scope epoch;UBlockMergeRegistry owner;owner.Rebuild(input,nullptr,16);Inspector borrow;owner.InspectStorage(borrow);
        if(!borrow.actual)throw std::runtime_error("manifest borrow unavailable");owner.Rebuild(*borrow.actual,nullptr,16,nullptr,&aliasSource,&aobs);
        aliasKnown=owner.GetMutableSourceCertificate().known;aliasPayload=Payload(owner,input);}
      end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
      check(aliasKnown&&aliasPayload&&Valid(alias,aliasSource,true)&&retired,"borrowed self input aliases entry once and self-assignment allocates zero");
      report["alias"]=alias.Rows();report["alias_source"]=Receipt(aliasSource);
      Json denials=Json::array();bool deniedOkay=true;
      for(auto phase:{MergeManifestPhase::ActiveAssignment,MergeManifestPhase::SortedCopy}){
        Probe deny;deny.deny=true;deny.deny_phase=phase;const MergeManifestObserver dobs{&deny,Probe::Before,Probe::After};
        MergeRebuildOperationReceipt denied;bool threw=false,unknown=false,payload=false;
        {observation::Scope epoch;UBlockMergeRegistry owner;try{owner.Rebuild(input,nullptr,16,nullptr,&denied,&dobs);}catch(const std::bad_alloc &){threw=true;unknown=!owner.GetMutableSourceCertificate().known;
          payload=phase==MergeManifestPhase::ActiveAssignment?owner.GetCubeDescriptors().empty():Payload(owner,input);}}
        end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
        const auto count=phase==MergeManifestPhase::ActiveAssignment?1u:2u;const auto &e=deny.events[deny.count?deny.count-1:0];
        deniedOkay=deniedOkay&&threw&&unknown&&payload&&deny.denial_applied&&deny.count==count&&e.finished&&!e.success&&
          e.before==e.after&&end.refusals==1&&!denied.Qualified()&&!denied.QualifiedManifest()&&retired;
        denials.push_back({{"phase",static_cast<int>(phase)},{"rows",deny.Rows()},{"source",Receipt(denied)},{"refusal_requests",end.refusals}});
      }
      check(deniedOkay,"real first assignment and sorted-copy allocation refusals preserve phase owners and retire exactly");report["refusals"]=denials;
      UBlockMergeRegistry retry;MergeRebuildOperationReceipt retrySource;retry.Rebuild(input,nullptr,16,nullptr,&retrySource);
      check(Payload(retry,input)&&retry.GetMutableSourceCertificate().known&&retrySource.QualifiedManifest()&&retrySource.Qualified(),"fresh exact retry restores payload and whole operation qualification");
      UBlockMergeRegistry bad;BlockDefinition d;d.Name="unsupported_manifest_entry";d.DigGroups.max_load_factor(.5f);bad.RegisterRuntimeBlock(d,{});
      Probe unknown;MergeRebuildOperationReceipt unknownSource;const MergeManifestObserver uobs{&unknown,Probe::Before,Probe::After};
      bad.Rebuild(input,nullptr,16,nullptr,&unknownSource,&uobs);
      check(!bad.GetMutableSourceCertificate().known&&!unknownSource.manifest_supported&&!unknownSource.QualifiedManifest()&&!unknownSource.Qualified()&&unknown.count==2&&
        !unknown.events[0].source.supported&&!unknown.events[0].source.additional&&!unknown.events[0].source.compound,
        "unsupported current entry never becomes source qualified from typed input or final census");report["unsupported_source"]=Receipt(unknownSource);
      const auto overflow=ComposeMergeManifestPhase(SIZE_MAX,1,1,true,false);
      check(overflow.overflow&&!overflow.supported&&overflow.requested==SIZE_MAX,"manifest compound overflow is checked without a huge allocation");
      check(retired,"all isolated manifest epochs retire every observed request");
    }
  }catch(const std::exception &error){report["exception"]=error.what();check(false,"fixture completed");}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_MANIFEST_PHASE_WITH_WHOLE_SOURCE";
  report["scope"]="A01.I regression slice for assignment/sorted copy. Whole source requires actual final commit and all8 families. Original phase checks retained;C05/C06/E12 and object/control/input admission remain separate obligations.";
  std::ofstream file(output,std::ios::binary);file<<report.dump(2)<<'\n';file.close();return !file||failures?1:0;
}
} // namespace cutum::merge_rebuild_manifest_fixture
