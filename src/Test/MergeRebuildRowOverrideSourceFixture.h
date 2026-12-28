#pragma once
#include "Test/MergeRebuildLoadPendingSourceFixture.h"
#include "Diagnostics/MemoryAccounting/TextureOverrideLoadOperationSource.h"

namespace cutum::merge_rebuild_rows_overrides_fixture
{
using Json=nlohmann::json;
namespace fs=std::filesystem;
namespace prior=merge_rebuild_load_pending_fixture;
inline Json Source(const MergeOperationPhaseAdmission &a)
{auto value=prior::Source(a);value["source_lines"]=a.source_lines;value["source_commas"]=a.source_commas;return value;}
struct Probe
{
  struct Stat {size_t before{},after{},peak{},requests{},max_bytes{};MergeOperationPhaseAdmission first,last;};
  std::array<Stat,12> stats{};
  size_t baseline{},attempts{},denied_before{},denied_after{},denied_attempts{};
  MergeOperationPhase active{},target{};
  bool open{},supported{true},bounds{true},deny{},applied{},finished{},denial_success{};
  static void Before(void *ctx,const MergeOperationPhaseAdmission &a) noexcept
  {
    auto &p=*static_cast<Probe *>(ctx);const auto i=static_cast<size_t>(a.stage);if(i>=p.stats.size()){p.supported=false;return;}
    auto &s=p.stats[i];if(!s.before)s.first=a;++s.before;s.last=a;s.max_bytes=std::max(s.max_bytes,a.read_bytes);
    p.supported=p.supported&&a.supported&&!a.overflow;
    std::lock_guard lock(observation::StateMutex);
    if(!p.open||p.active!=a.stage){p.baseline=observation::State.live;p.attempts=observation::State.attempts;observation::State.peak=p.baseline;}
    p.active=a.stage;p.open=true;
    if(p.deny&&!p.applied&&a.stage==p.target&&a.supported&&
      ((a.stage==MergeOperationPhase::MapRow||a.stage==MergeOperationPhase::OverrideFace)?a.incoming_source>0:a.read_bytes>0))
    {p.applied=true;p.denied_before=observation::State.live;p.denied_attempts=observation::State.attempts;observation::State.fail_after=observation::State.attempts;}
  }
  static void After(void *ctx,const MergeOperationPhaseAdmission &a,bool success) noexcept
  {
    auto &p=*static_cast<Probe *>(ctx);const auto i=static_cast<size_t>(a.stage);if(i>=p.stats.size())return;
    std::lock_guard lock(observation::StateMutex);auto &s=p.stats[i];++s.after;s.peak=std::max(s.peak,observation::State.peak);
    s.requests+=observation::State.attempts-p.attempts;p.bounds=p.bounds&&a.supported&&observation::State.peak<=a.compound;
    if(p.applied&&!p.finished){p.finished=true;p.denial_success=success;p.denied_after=observation::State.live;p.denied_attempts=observation::State.attempts-p.denied_attempts;}
    observation::State.fail_after=SIZE_MAX;p.open=false;
  }
  Json Rows() const
  {Json rows=Json::array();for(size_t i=0;i<stats.size();++i){const auto &s=stats[i];rows.push_back({{"stage",i},{"before_count",s.before},{"after_count",s.after},{"max_observed_peak",s.peak},{"requests",s.requests},{"max_bytes",s.max_bytes},{"first",Source(s.first)},{"last",Source(s.last)}});}return rows;}
};
inline bool Qualified(const MergeRebuildOperationReceipt &r)
{return r.coverage==MergeRebuildOperationReceipt::ImplementedPrefix&&r.prefix_supported&&!r.overflow&&r.QualifiedPrefix()==r.prefix_peak&&r.prefix_peak>0&&
  r.prefix_peak==std::max({r.manifest_peak,r.load_pending_peak,r.map_rows_peak,r.definitions_peak,r.overrides_peak,r.atlas_peak,r.runtime_peak,r.ids_peak})&&
  r.map_rows_peak&&r.definitions_peak&&r.overrides_peak&&r.whole_supported&&r.complete&&r.whole_upper>=r.prefix_peak&&r.Qualified()==r.whole_upper;}
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path output(reportPath);if(fs::exists(output))return 1;
  Json report={{"schema","merge-rebuild-rows-overrides-operation-source.v4"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool good,const char *label){report["checks"].push_back({{"check",label},{"passed",good}});if(!good){++failures;if(!report.contains("first_failure"))report["first_failure"]=label;}};
  try
  {
    const auto root=output.parent_path()/(output.stem().string()+"-owned-files");if(fs::exists(root))throw std::runtime_error("fresh IIb fixture directory required");
    const auto write=[](const fs::path &path,const std::string &text){fs::create_directories(path.parent_path());std::ofstream f(path,std::ios::binary);f<<text;f.close();if(!f)throw std::runtime_error("write IIb source");};
    const std::string name="long_"+std::string(40,'n'),qualified="dup::"+name,J="external/json/"+std::string(120,'j'),Y="external/yaml/"+std::string(110,'y'),base="external/default";
    std::vector<ResourcePackManifest> packs(5);const std::array<std::string,5> ids{{"base","json","dup","skip","absent"}};
    for(size_t i=0;i<packs.size();++i){packs[i].Id=ids[i];packs[i].Root=root/ids[i];packs[i].EffectivePriority=int(i);packs[i].MergeMode=PackMergeMode::Override;}
    packs[2].MergeMode=PackMergeMode::Duplicate;packs[3].MergeMode=PackMergeMode::SkipExisting;
    const auto row=[&](size_t pack,const std::string &n,int id,const std::string &display){write(packs[pack].Root/"blocks"/(n+".json"),Json{{"name",n},{"id",kPackBlockIdMin+id},{"displayName",display},{"types",Json::array({"solid"})},{"textures",std::array<std::string,6>{{base,base,base,base,base,base}}}}.dump()+"\r\n");};
    row(0,name,941,"base");row(0,"B",944,"B");row(1,name,942,"replaced");row(1,"C",945,"C");row(2,name,943,"duplicate");row(3,name,946,"ignored");
    const auto face=[](const std::string &stem,const char *where){return Json{{"stem",stem},{"faces",Json::array({where})}};};
    const auto json=Json{{name,face(J,"top")},{"B",face("external/b","front")},{"ignored_wide",std::string(5000,'d')+"\xc3\xa9"}}.dump()+"\n";
    std::string physicalJson=json;physicalJson.insert(physicalJson.size()-1,1,'\r');write(packs[1].Root/"texture_overrides.json",physicalJson);
    write(packs[1].Root/"texture_overrides.yaml",name+":\r\n stem: external/should_not_win\r\n");
    const std::string yaml=qualified+":\n faces: [sides]\n stem: "+Y+"\n";std::string physicalYaml;for(char c:yaml){if(c=='\n')physicalYaml+='\r';physicalYaml+=c;}write(packs[2].Root/"texture_overrides.yaml",physicalYaml);
    const auto payload=[&](const UBlockMergeRegistry &owner){
      const auto &rows=owner.GetCubeDescriptors();if(rows.size()!=4)return false;size_t matched=0;
      for(const auto &d:rows){std::array<std::string,6> expected{{base,base,base,base,base,base}};BlockId id=0;
        if(d.Name==name){expected[4]=J;id=kPackBlockIdMin+942;}else if(d.Name=="B"){expected[0]="external/b";id=kPackBlockIdMin+944;}
        else if(d.Name=="C")id=kPackBlockIdMin+945;else if(d.Name==qualified){for(size_t i=0;i<4;++i)expected[i]=Y;id=kPackBlockIdMin+943;}else return false;
        if(d.Id!=id||d.Stems!=expected)return false;++matched;}return matched==4;};
    UBlockingWorkPump::Clear();UBlockMergeRegistry ordinary;MergeRebuildOperationReceipt ordinarySource;ordinary.Rebuild(packs,nullptr,16,nullptr,&ordinarySource);
    const bool ordinaryKnown=ordinary.GetMutableSourceCertificate().known;
    check(payload(ordinary),"ordinary null-observer IIb preserves exact merged rows and final face stems");
    Probe normal;const MergeOperationPhaseObserver observer{&normal,Probe::Before,Probe::After};MergeRebuildOperationReceipt source;bool normalPayload=false,normalKnown=false,retired=true;
    TextureOverrideSourceReceipt overrides;
    {observation::Scope epoch;UBlockMergeRegistry owner;owner.Rebuild(packs,nullptr,16,nullptr,&source,nullptr,&observer);normalPayload=payload(owner);normalKnown=owner.GetMutableSourceCertificate().known;overrides=owner.GetOverrideFileSource();}
    auto end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
    check(normalPayload,"witnessed IIb preserves exact merged rows and final face stems");
    const bool declared=ordinaryKnown&&normalKnown&&Qualified(ordinarySource)&&Qualified(source)&&normal.supported&&retired;
    check(declared,"actual ordered map definition override feeds qualify within implemented families255");
    report["normal"]=normal.Rows();report["normal_source"]=prior::Receipt(source);report["ordinary_source"]=prior::Receipt(ordinarySource);report["ordinary_known_without_observer"]=ordinaryKnown;report["witnessed_known"]=normalKnown;
    report["layout"]={{"M",sizeof(UBlockMergeRegistry)},{"pending_observer",sizeof(MergePendingSourceObserver)},{"operation_receipt",sizeof(MergeRebuildOperationReceipt)},{"phase_admission",sizeof(MergeOperationPhaseAdmission)},{"override_admission",sizeof(TextureOverrideLoadAdmission)},{"override_source_stack",sizeof(TextureOverrideLoadOperationSource)},{"override_consumer",sizeof(TextureOverrideLoadOperationConsumer)}};
    if(declared)
    {
      check(normal.bounds,"all prospective live phase compounds dominate observed requests without old peak sums");
      const auto &st=normal.stats;const bool finite=st[5].before==5&&st[5].after==5&&st[6].before==4&&st[6].after==4&&st[6].requests==0&&
        st[7].before==5&&st[7].after==5&&st[8].before==3&&st[8].after==1&&st[8].max_bytes==json.size()&&st[9].before==1&&st[9].after==1&&
        st[10].before==yaml.size()+1&&st[10].after==1&&st[10].max_bytes==yaml.size()&&st[11].before==6&&st[11].after==6&&
        overrides.json_files==1&&overrides.yaml_files==1&&overrides.logical_bytes==json.size()+yaml.size();
      check(finite,"definition assignment reuses backing with zero new requests and exact finite stage counts");
      report["authored_override_json_logical_bytes"]=json.size();report["authored_override_yaml_logical_bytes"]=yaml.size();report["actual_override_logical_bytes"]=overrides.logical_bytes;
      Json denials=Json::array();bool deniedAll=true;
      for(auto stage:{MergeOperationPhase::MapRow,MergeOperationPhase::OverrideJsonWindow,MergeOperationPhase::OverrideYamlPrefix,MergeOperationPhase::OverrideFace})
      {
        Probe deny;deny.deny=true;deny.target=stage;const MergeOperationPhaseObserver refused{&deny,Probe::Before,Probe::After};MergeRebuildOperationReceipt denied;bool threw=false,unknown=false;
        {observation::Scope epoch;UBlockMergeRegistry owner;try{owner.Rebuild(packs,nullptr,16,nullptr,&denied,nullptr,&refused);}catch(const std::bad_alloc &){threw=true;}unknown=!owner.GetMutableSourceCertificate().known;}
        end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
        const bool good=unknown&&deny.applied&&deny.finished&&!deny.denial_success&&deny.denied_attempts==1&&end.refusals==1&&deny.denied_after<=deny.denied_before&&
          !denied.QualifiedPrefix()&&!denied.Qualified()&&retired;
        deniedAll=deniedAll&&good;denials.push_back({{"stage",int(stage)},{"passed",good},{"threw_bad_alloc",threw},{"unknown",unknown},{"target_attempts",deny.denied_attempts},{"refusal_requests",end.refusals},{"before_live",deny.denied_before},{"after_live",deny.denied_after},{"source",prior::Receipt(denied)},{"rows",deny.Rows()}});
      }
      report["refusals"]=denials;check(deniedAll,"first actual map JSON YAML and face allocation refusals retire phase owners and never qualify");
      UBlockMergeRegistry retry;MergeRebuildOperationReceipt retrySource;retry.Rebuild(packs,nullptr,16,nullptr,&retrySource);
      check(payload(retry)&&retry.GetMutableSourceCertificate().known&&Qualified(retrySource),"fresh exact retry restores payload and whole qualification");
      UBlockMergeRegistry bad;BlockDefinition d;d.Name="unsupported_IIb_entry";d.DigGroups.max_load_factor(.5f);bad.RegisterRuntimeBlock(d,{});MergeRebuildOperationReceipt unknown;bad.Rebuild(packs,nullptr,16,nullptr,&unknown);
      check(!bad.GetMutableSourceCertificate().known&&!unknown.QualifiedPrefix()&&!unknown.Qualified(),"unsupported entry never becomes qualified through completed rows or final census");report["unsupported_source"]=prior::Receipt(unknown);
      NameStorageEnvelope sum{SIZE_MAX,true,false};NameStorageAdd(sum,1);const auto j=CatalogJsonReadWindow::Bound(SIZE_MAX,CatalogJsonKind::Overrides);const auto y=BoundTextureOverrideYamlSource({SIZE_MAX,SIZE_MAX,SIZE_MAX,false});
      check(sum.overflow&&!sum.supported&&j.overflow&&y.overflow,"checked map override and JSON prefix overflow refuse without huge allocations");
      check(retired,"all isolated IIb epochs retire every observed request");
    }
  }
  catch(const std::exception &error){report["exception"]=error.what();check(false,"fixture completed");}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_ROWS_OVERRIDES_WITH_WHOLE_SOURCE";
  report["scope"]="IIb regression slice,implemented255/255 including all8 families;whole requires actual final commit. Original phase checks retained;other ownership/provider obligations remain open.";
  std::ofstream file(output,std::ios::binary);file<<report.dump(2)<<'\n';file.close();return !file||failures?1:0;
}
} // namespace cutum::merge_rebuild_rows_overrides_fixture
