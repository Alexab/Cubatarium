#pragma once
#include "Test/MergeRebuildLoadPendingSourceFixture.h"
#include "ResourcePacks/MergeAtlasSourceFrame.h"
#include <iomanip>
#include <sstream>
namespace cutum::merge_rebuild_atlas_fixture
{
using Json=nlohmann::json;namespace fs=std::filesystem;namespace prior=merge_rebuild_load_pending_fixture;
inline Json Admission(const MergeAtlasAdmission &a)
{return {{"step",int(a.step)},{"pass",a.pass},{"face",a.face},{"current_m",a.current_m},{"input_extra",a.input_extra},{"sorted",a.sorted},
  {"cache_domain",a.cache_domain},{"old_cache_payload",a.old_cache_payload},{"current_cache_payload",a.current_cache_payload},
  {"owners",a.owners},{"memo",a.memo},{"raw",a.raw_text},{"resolved",a.resolved_text},{"key",a.key_text},{"filesystem",a.filesystem},
  {"additional",a.additional},{"local",a.local_compound},{"compound",a.compound},{"cache_identity",a.cache_identity},{"cache_generation",a.cache_generation},
  {"cache_after_payload",a.cache_after_payload},{"cache_after_generation",a.cache_after_generation},{"supported",a.supported},{"overflow",a.overflow}};}
struct Probe
{
  struct Stat {size_t before{},after{},peak{},requests{};MergeAtlasAdmission first,last;};std::array<Stat,10> stats{};
  size_t baseline{},attempts{},max_pass{},denied_before{},denied_after{},denied_attempts{};bool supported{true},bounds{true},deny{},applied{},finished{},denial_success{},cache_join{true};
  MergeAtlasStep target{};std::array<size_t,2> manifest_cache{};size_t manifests{};
  static void ManifestBefore(void *ctx,const MergeManifestAdmission &a) noexcept
  {auto &p=*static_cast<Probe *>(ctx);if(p.manifests<2)p.manifest_cache[p.manifests++]=a.cache_domain;}
  static void Before(void *ctx,const MergeAtlasAdmission &a) noexcept
  {
    auto &p=*static_cast<Probe *>(ctx);auto &s=p.stats[size_t(a.step)];if(!s.before)s.first=a;++s.before;s.last=a;p.max_pass=std::max(p.max_pass,a.pass);p.supported=p.supported&&a.supported&&!a.overflow;
    std::lock_guard lock(observation::StateMutex);p.baseline=observation::State.live;p.attempts=observation::State.attempts;observation::State.peak=p.baseline;
    if(p.deny&&!p.applied&&a.step==p.target&&a.supported&&a.additional){p.applied=true;p.denied_before=observation::State.live;p.denied_attempts=observation::State.attempts;observation::State.fail_after=observation::State.attempts;}
  }
  static void After(void *ctx,const MergeAtlasAdmission &a,bool success) noexcept
  {
    auto &p=*static_cast<Probe *>(ctx);auto &s=p.stats[size_t(a.step)];s.last=a;++s.after;
    std::lock_guard lock(observation::StateMutex);s.peak=std::max(s.peak,observation::State.peak);s.requests+=observation::State.attempts-p.attempts;
    p.bounds=p.bounds&&a.supported&&observation::State.peak<=a.compound;
    if(a.step==MergeAtlasStep::Placeholder&&success)p.cache_join=p.cache_join&&a.cache_after_generation==a.cache_generation+1&&a.cache_after_payload>0;
    if(p.applied&&!p.finished){p.finished=true;p.denial_success=success;p.denied_after=observation::State.live;p.denied_attempts=observation::State.attempts-p.denied_attempts;}
    observation::State.fail_after=SIZE_MAX;
  }
  Json Rows() const
  {Json rows=Json::array();for(size_t i=0;i<stats.size();++i){const auto &s=stats[i];rows.push_back({{"step",i},{"before_count",s.before},{"after_count",s.after},{"max_observed_peak",s.peak},{"requests",s.requests},{"first",Admission(s.first)},{"last",Admission(s.last)}});}return rows;}
};
struct Scene
{
  std::unique_ptr<UBlockMergeRegistry> owner;
  std::vector<ResourcePackManifest> packs;
  std::shared_ptr<UPlaceholderTextureCache> cache;
  std::string name,raw,expected;
  size_t old_cache{},input_cache{},expected_passes{1};bool placeholder{},runtime{};
};
inline std::string Placeholder(const std::string &name,int face)
{std::ostringstream s;s<<"__ph_"<<std::hex<<std::setw(8)<<std::setfill('0')<<uint32_t(std::hash<std::string>{}(name+"|"+std::to_string(face)+"|16"));return s.str();}
inline Scene Prepare(const fs::path &root,int mode)
{
  Scene s;s.owner=std::make_unique<UBlockMergeRegistry>();s.name="atlas_"+std::string(24,'n');s.raw="stone_"+std::string(24,'s');
  s.packs.resize(2);for(size_t i=0;i<2;++i){s.packs[i].Id=(i?"donor_":"owner_")+std::string(18,i?'d':'o');s.packs[i].Root=root/std::to_string(i);s.packs[i].EffectivePriority=int(i);}
  const auto write=[](const fs::path &path,const std::string &text){fs::create_directories(path.parent_path());std::ofstream f(path,std::ios::binary);f<<text;f.close();if(!f)throw std::runtime_error("write atlas fixture");};
  if(mode==0)s.raw="external/"+std::string(30,'e');
  s.expected=s.raw;
  if(mode==1){write(s.packs[0].Root/"textures/blocks"/(s.raw+".png"),"");s.expected=s.packs[0].Id+"/"+s.raw;}
  if(mode==2){write(s.packs[1].Root/"textures/blocks"/(s.raw+".png"),"");s.expected=s.packs[1].Id+"/"+s.raw;}
  if(mode>=4)
  {
    s.placeholder=true;s.cache=std::make_shared<UPlaceholderTextureCache>(root/"cache",16,glm::vec3(.2f),mode==4?2:16);
    if(mode==5)for(int f=0;f<6;++f)(void)s.cache->GetOrCreateStem(s.name,f,16);
    if(mode==6){auto old=std::make_shared<UPlaceholderTextureCache>(root/"old",129,glm::vec3(.2f));(void)old->GetOrCreateStem("old_large",0,129);
      s.old_cache=old->GetRetainedSourceSnapshot().Qualified();s.owner->Rebuild({},old,16);old.reset();}
    if(mode==7)s.owner->Rebuild({},s.cache,16);
    if(mode==8){BlockDefinition d;d.Name="runtime_subject";d.Types={"solid"};std::array<std::string,6> stems;stems.fill("external/runtime");s.owner->RegisterRuntimeBlock(d,stems);s.runtime=true;s.expected_passes=2;}
    s.input_cache=s.cache->GetRetainedSourceSnapshot().Qualified();
  }
  write(s.packs[0].Root/"blocks/subject.json",Json{{"name",s.name},{"id",kPackBlockIdMin+941},{"types",Json::array({"solid"})},{"textures",std::array<std::string,6>{{s.raw,s.raw,s.raw,s.raw,s.raw,s.raw}}}}.dump()+"\r\n");
  return s;
}
inline bool Payload(const Scene &s)
{
  const auto &rows=s.owner->GetCubeDescriptors();if(rows.size()!=(s.runtime?2:1))return false;size_t seen=0;
  for(const auto &row:rows){if(row.Name==s.name){if(row.Id!=kPackBlockIdMin+941)return false;for(int f=0;f<6;++f)if(row.Stems[size_t(f)]!=(s.placeholder?Placeholder(s.name,f):s.expected))return false;++seen;}
    else if(s.runtime&&row.Name=="runtime_subject"){for(const auto &stem:row.Stems)if(stem!="external/runtime")return false;}else return false;}
  return seen==1;
}
inline bool Qualified(const MergeRebuildOperationReceipt &r)
{return r.coverage==MergeRebuildOperationReceipt::ImplementedPrefix&&r.prefix_supported&&!r.overflow&&r.QualifiedPrefix()==r.prefix_peak&&r.atlas_peak>0&&
  r.prefix_peak==std::max({r.manifest_peak,r.load_pending_peak,r.map_rows_peak,r.definitions_peak,r.overrides_peak,r.atlas_peak,r.runtime_peak,r.ids_peak})&&
  !r.whole_supported&&!r.complete&&!r.whole_upper&&!r.Qualified();}
inline void Retire(Scene &scene) {scene.owner.reset();scene.cache.reset();}
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path output(reportPath);if(fs::exists(output))return 1;
  Json report={{"schema","merge-rebuild-atlas-operation-source.v2"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool good,const char *label){report["checks"].push_back({{"check",label},{"passed",good}});if(!good){++failures;if(!report.contains("first_failure"))report["first_failure"]=label;}};
  try
  {
    const auto root=output.parent_path()/(output.stem().string()+"-owned-files");if(fs::exists(root))throw std::runtime_error("fresh atlas root required");UBlockingWorkPump::Clear();
    {UPlaceholderTextureCache warm(root/"warm-provider",16,glm::vec3(.2f));(void)warm.GetOrCreateStem("warm",0,16);}
    auto ordinary=Prepare(root/"ordinary",1);MergeRebuildOperationReceipt ordinarySource;ordinary.owner->Rebuild(ordinary.packs,ordinary.cache,16,nullptr,&ordinarySource);
    const bool ordinaryKnown=ordinary.owner->GetMutableSourceCertificate().known;check(Payload(ordinary),"ordinary null-observer atlas preserves exact descriptors and stem policy");Retire(ordinary);
    auto scene=Prepare(root/"normal",1);Probe normal;const MergeAtlasObserver observer{&normal,Probe::Before,Probe::After};const MergeManifestObserver manifest{&normal,Probe::ManifestBefore,nullptr};MergeRebuildOperationReceipt source;bool normalPayload=false,normalKnown=false,retired=true;
    {observation::Scope epoch;scene.owner->Rebuild(scene.packs,scene.cache,16,nullptr,&source,&manifest,nullptr,&observer);normalPayload=Payload(scene);normalKnown=scene.owner->GetMutableSourceCertificate().known;}
    Retire(scene);auto end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
    check(normalPayload,"witnessed atlas preserves exact descriptors and stem policy");
    const bool declared=ordinaryKnown&&normalKnown&&Qualified(ordinarySource)&&Qualified(source)&&normal.supported&&retired;
    check(declared,"actual atlas declaration and same-call inputs qualify implemented families255 only");
    report["normal"]=normal.Rows();report["normal_source"]=prior::Receipt(source);report["ordinary_source"]=prior::Receipt(ordinarySource);report["ordinary_known_without_observer"]=ordinaryKnown;report["witnessed_known"]=normalKnown;
    report["layout"]={{"M",sizeof(UBlockMergeRegistry)},{"operation_receipt",sizeof(MergeRebuildOperationReceipt)},{"generic_admission",sizeof(MergeOperationPhaseAdmission)},{"manifest_admission",sizeof(MergeManifestAdmission)},{"atlas_admission",sizeof(MergeAtlasAdmission)},{"atlas_frame",sizeof(MergeAtlasSourceFrame)},{"atlas_observer",sizeof(MergeAtlasObserver)}};
    if(declared)
    {
      bool bounded=normal.bounds,aliases=true,joined=true,scenes=true;Json cases=Json::array();
      const std::array<const char*,9> names{{"external_stem_no_cache","owner_texture_and_memo_hit","cross_pack_fallback","missing_stem_no_placeholder","cold_placeholder_eviction","warm_placeholder","old_cache_sole_owner_swap","same_cache_alias","runtime_second_atlas_pass"}};
      for(int mode=0;mode<9;++mode)
      {
        auto current=Prepare(root/("s"+std::to_string(mode)),mode);const auto old=current.old_cache,input=current.input_cache,expected=current.expected_passes;Probe p;const MergeAtlasObserver watch{&p,Probe::Before,Probe::After};const MergeManifestObserver entry{&p,Probe::ManifestBefore,nullptr};MergeRebuildOperationReceipt receipt;bool payload=false,known=false;
        {observation::Scope epoch;current.owner->Rebuild(current.packs,current.cache,16,nullptr,&receipt,&entry,nullptr,&watch);payload=Payload(current);known=current.owner->GetMutableSourceCertificate().known;}
        const auto first=p.stats[0].first;const bool identity=mode!=6?mode!=7||p.manifest_cache[0]==input:p.manifest_cache[0]==old+input&&first.old_cache_payload==0;
        const bool good=payload&&known&&Qualified(receipt)&&p.supported&&p.max_pass+1==expected&&p.stats[0].before==expected&&p.stats[0].after==expected;
        scenes=scenes&&good;bounded=bounded&&p.bounds;aliases=aliases&&identity;joined=joined&&p.cache_join&&(mode<4||p.stats[9].before==6*expected&&p.stats[9].after==6*expected);
        cases.push_back({{"id",names[size_t(mode)]},{"passed",good},{"expected_passes",expected},{"old_cache_entry",old},{"input_cache_entry",input},{"manifest_cache",p.manifest_cache},{"identity_passed",identity},{"placeholder_join",p.cache_join},{"source",prior::Receipt(receipt)},{"rows",p.Rows()}});
        Retire(current);end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
      }
      report["cases"]=cases;check(bounded,"actual current index memo and string phases dominate observed requests");check(aliases,"cache identities alias once and old sole-owner payload retires at swap");
      check(joined,"actual placeholder producer generation and retained payload rejoin before assignment");check(scenes,"all nine finite scenes preserve normal semantics and required atlas pass counts");
      Json denials=Json::array();bool deniedAll=true;
      for(auto step:{MergeAtlasStep::Containers,MergeAtlasStep::OwnerInsert,MergeAtlasStep::RawCopy,MergeAtlasStep::LookupKey,MergeAtlasStep::MemoInsert,MergeAtlasStep::ResolvedReturn,MergeAtlasStep::StemAssign,MergeAtlasStep::Placeholder})
      {
        auto denied=Prepare(root/("d"+std::to_string(int(step))),step==MergeAtlasStep::Placeholder?4:1);Probe p;p.deny=true;p.target=step;const MergeAtlasObserver watch{&p,Probe::Before,Probe::After};MergeRebuildOperationReceipt receipt;bool threw=false,unknown=false;
        {observation::Scope epoch;try{denied.owner->Rebuild(denied.packs,denied.cache,16,nullptr,&receipt,nullptr,nullptr,&watch);}catch(const std::bad_alloc &){threw=true;}unknown=!denied.owner->GetMutableSourceCertificate().known;}
        Retire(denied);end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
        const bool refused=threw&&unknown&&p.applied&&p.finished&&!p.denial_success&&p.denied_attempts==1&&end.refusals==1&&!receipt.QualifiedPrefix()&&!receipt.Qualified()&&retired;
        auto retry=Prepare(root/("r"+std::to_string(int(step))),step==MergeAtlasStep::Placeholder?4:1);MergeRebuildOperationReceipt retried;retry.owner->Rebuild(retry.packs,retry.cache,16,nullptr,&retried);const bool retriedGood=Payload(retry)&&retry.owner->GetMutableSourceCertificate().known&&Qualified(retried);Retire(retry);
        deniedAll=deniedAll&&refused&&retriedGood;denials.push_back({{"step",int(step)},{"passed",refused&&retriedGood},{"refusal_requests",end.refusals},{"target_attempts",p.denied_attempts},{"unknown",unknown},{"retry",retriedGood},{"source",prior::Receipt(receipt)},{"rows",p.Rows()}});
      }
      report["refusals"]=denials;check(deniedAll,"selected real allocating atlas phases refuse and retire owners before exact fresh retry");
      UBlockMergeRegistry bad;BlockDefinition d;d.Name="unsupported_atlas_entry";d.DigGroups.max_load_factor(.5f);bad.RegisterRuntimeBlock(d,{});auto inputs=Prepare(root/"unknown",1);MergeRebuildOperationReceipt unknown;bad.Rebuild(inputs.packs,nullptr,16,nullptr,&unknown);
      NameStorageEnvelope sum{SIZE_MAX,true,false};NameStorageAdd(sum,1);
      check(!bad.GetMutableSourceCertificate().known&&!unknown.QualifiedPrefix()&&!unknown.Qualified()&&sum.overflow&&!sum.supported,"unknown source and checked overflow never qualify through successful rows or census");report["unsupported_source"]=prior::Receipt(unknown);
      check(retired,"all isolated atlas epochs retire every observed request");
    }
  }
  catch(const std::exception &error){report["exception"]=error.what();check(false,"fixture completed");}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_SCOPED_ATLAS_PREFIX_A01_IV_OPEN";
  report["scope"]="Atlas regression slice,implemented255/255 and whole0. IV full original8case A01 acceptance remains OPEN. Cache object/control and full domain ownership remain A02-A04 obligations.";
  std::ofstream out(output,std::ios::binary);out<<report.dump(2)<<'\n';out.close();return !out||failures?1:0;
}
} // namespace cutum::merge_rebuild_atlas_fixture
