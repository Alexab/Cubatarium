#pragma once
#include "Diagnostics/MemoryAccounting/CatalogInputFamilySource.h"
#include "Test/MergeRebuildWholeSourceFixture.h"
#include "Test/CatalogBoundProfileFixture.h"
namespace cutum::catalog_input_family_source_fixture
{
using Json=nlohmann::json;namespace fs=std::filesystem;namespace tail=merge_rebuild_runtime_ids_fixture;
struct Scene
{
  tail::Scene input;std::shared_ptr<UBlockMergeRegistry> root;std::shared_ptr<UPlaceholderTextureCache> cache;
  void Retire() {root.reset();cache.reset();}
};
inline Scene Prepare(const fs::path &path,bool cache=false,bool large=false)
{
  Scene s;s.input=tail::Prepare(path,large?9:1);s.input.owner.reset();s.root=std::make_shared<UBlockMergeRegistry>();
  if(cache)s.cache=std::make_shared<UPlaceholderTextureCache>(path/"cache",16,glm::vec3(.2f));
  s.root->Rebuild(s.input.packs,s.cache,16);return s;
}
inline bool Payload(const Scene &s)
{
  const auto &rows=s.root->GetCubeDescriptors();if(rows.size()!=s.input.expected.size()||s.root->GetNameToId().size()!=rows.size())return false;
  for(const auto &row:rows){const auto it=std::find_if(s.input.expected.begin(),s.input.expected.end(),[&](const auto &v){return v.first==row.Name;});
    if(it==s.input.expected.end()||row.Id!=it->second||!s.root->HasBlockId(row.Id))return false;for(const auto &stem:row.Stems)if(stem!=tail::Stem())return false;}
  return true;
}
inline Json Envelope(const RetainedCatalogEnvelope &s) {return {{"payload_upper",s.requested_heap_upper},{"decoder",s.decoder_request_bytes},{"supported",s.supported},{"overflow",s.overflow}};}
inline Json Stamp(const CatalogInputSourceStamp &s) {return {{"root_revision",s.revision},{"child_revision",s.child_revision},{"child_identity",s.child_identity}};}
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path output(reportPath);if(fs::exists(output))return 1;
  Json report={{"schema","catalog-input-family-source.v2"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool good,const char *label){report["checks"].push_back({{"check",label},{"passed",good}});if(!good){++failures;if(!report.contains("first_failure"))report["first_failure"]=label;}};
  try
  {
    const auto path=output.parent_path()/(output.stem().string()+"-owned-files");if(fs::exists(path))throw std::runtime_error("fresh A02 source root required");UBlockingWorkPump::Clear();
    {UPlaceholderTextureCache warm(path/"warm-provider",16,glm::vec3(.2f));(void)warm.GetOrCreateStem("warm",0,16);}
    auto ordinary=Prepare(path/"ordinary");const auto ordinaryProfile=ReadBlockMergeInputFamily(ordinary.root);const auto ordinarySource=ordinaryProfile.Current();
    const bool ordinaryKnown=ordinary.root->GetMutableSourceCertificate().known;check(Payload(ordinary),"ordinary catalog source preserves exact payload semantics");ordinary.Retire();
    auto normal=Prepare(path/"normal",true);CatalogInputVersionSource profile;CatalogSourcedInputProfiles frame;RetainedCatalogEnvelope current;CatalogSourcedInputProfiles::Result added;observation::Counts metadata;bool retired=true;
    {observation::Scope epoch;profile=ReadBlockMergeInputFamily(normal.root);current=profile.Current();added=frame.Add(CatalogInputFamily::BlockMerge,profile);metadata=observation::Snapshot();}
    const bool normalKnown=normal.root->GetMutableSourceCertificate().known;check(Payload(normal),"witnessed catalog source preserves exact payload semantics");
    const auto actualMask=frame.CurrentFamilies();const bool declared=ordinaryKnown&&normalKnown&&ordinarySource.supported&&current.supported&&added==CatalogSourcedInputProfiles::Result::Added&&actualMask==4&&metadata.attempts==0;
    check(declared,"actual typed BlockMerge producer supplies only family4 of511");
    report["ordinary_root_known"]=ordinaryKnown;report["witnessed_root_known"]=normalKnown;report["ordinary_source"]=Envelope(ordinarySource);report["normal_source"]=Envelope(current);report["normal_stamp"]=Stamp(profile.Stamp());report["actual_family_mask"]=actualMask;
    report["layout"]={{"M",sizeof(UBlockMergeRegistry)},{"cache",sizeof(UPlaceholderTextureCache)},{"version_source",sizeof(CatalogInputVersionSource)},{"source_frame",sizeof(CatalogSourcedInputProfiles)},{"merge_snapshot",sizeof(BlockMergeInputFamilySnapshot)},{"operation_receipt",sizeof(MergeRebuildOperationReceipt)}};
    if(declared)
    {
      const auto rootSource=normal.root->GetInputFamilySourceSnapshot();const auto child=rootSource.cache.Qualified();
      check(current.requested_heap_upper==rootSource.current.Qualified()+child&&child>0&&profile.Stamp().revision==rootSource.current.generation&&profile.Stamp().child_revision==rootSource.cache.generation&&profile.Stamp().child_identity==rootSource.cache_identity,
        "current root and distinct child payload compose once without census or operation peaks");
      report["normal_parts"]={{"root",rootSource.current.Qualified()},{"child",child}};
      const auto uses=normal.root.use_count();auto alias=ReadBlockMergeInputFamily(normal.root);const bool aliasOnce=frame.Add(CatalogInputFamily::BlockMerge,alias)==CatalogSourcedInputProfiles::Result::Alias&&frame.CurrentFamilies()==4&&normal.root.use_count()==uses;
      std::shared_ptr<const UBlockMergeRegistry> anotherControl(normal.root.get(),[](const UBlockMergeRegistry *){});auto wrongControl=ReadBlockMergeInputFamily(anotherControl);
      CatalogSourcedInputProfiles control;control.Add(CatalogInputFamily::BlockMerge,profile);const bool rejectedControl=control.Add(CatalogInputFamily::BlockMerge,wrongControl)==CatalogSourcedInputProfiles::Result::Rejected&&control.CurrentFamilies()==0;
      auto other=Prepare(path/"other");auto otherProfile=ReadBlockMergeInputFamily(other.root);CatalogSourcedInputProfiles roots;roots.Add(CatalogInputFamily::BlockMerge,profile);const bool rejectedRoot=roots.Add(CatalogInputFamily::BlockMerge,otherProfile)==CatalogSourcedInputProfiles::Result::Rejected&&roots.CurrentFamilies()==0;
      CatalogSourcedInputProfiles wrongFamily;const bool rejectedFamily=wrongFamily.Add(CatalogInputFamily::FeaturesRefs,profile)==CatalogSourcedInputProfiles::Result::Rejected&&wrongFamily.CurrentFamilies()==0;
      check(aliasOnce&&rejectedControl&&rejectedRoot&&rejectedFamily,"exact aliases deduplicate and conflicting object control or expected family rejects");
      report["identity_controls"]={{"exact_alias_once",aliasOnce},{"conflicting_control",rejectedControl},{"conflicting_root",rejectedRoot},{"wrong_family",rejectedFamily},{"strong_count_before",uses},{"strong_count_after",normal.root.use_count()}};
      auto mutated=Prepare(path/"mutated");auto before=ReadBlockMergeInputFamily(mutated.root);const auto stampBefore=before.Stamp();mutated.root->SetWorldgenOwnerPackId(std::string(80,'w'));auto after=ReadBlockMergeInputFamily(mutated.root);
      const bool changedRoot=!before.Current().supported&&after.Current().supported&&after.Stamp().revision==stampBefore.revision+1;
      const auto childBefore=profile.Stamp();(void)normal.cache->GetOrCreateStem("child_only",0,16);auto childAfter=ReadBlockMergeInputFamily(normal.root);
      const bool changedChild=!profile.Current().supported&&frame.CurrentFamilies()==0&&childAfter.Current().supported&&childAfter.Stamp().revision==childBefore.revision&&childAfter.Stamp().child_revision>childBefore.child_revision;
      check(changedRoot&&changedChild,"root mutation and placeholder-only mutation invalidate stale source versions");report["version_controls"]={{"root_changed",changedRoot},{"child_changed_without_root_revision",changedChild},{"before",Stamp(childBefore)},{"after",Stamp(childAfter.Stamp())}};
      auto wrongStamp=childAfter.Stamp();++wrongStamp.revision;const bool wrongVersion=!childAfter.Current(wrongStamp).supported;size_t weakTail=0;bool expired=false;
      {observation::Scope epoch;auto owner=std::make_shared<UBlockMergeRegistry>();auto local=ReadBlockMergeInputFamily(owner);owner.reset();weakTail=observation::Snapshot().live;expired=!local.Current().supported;local={};}
      auto end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
      check(wrongVersion&&expired&&weakTail>0,"wrong expected version and expired ordinary owner never validate");report["expired_owner"]={{"unqualified",expired},{"weak_control_tail_live",weakTail},{"retired",!end.live&&!end.blocks}};
      auto large=Prepare(path/"large",false,true);auto full=ReadBlockMergeInputFamily(large.root);const auto fullPayload=full.Current().requested_heap_upper;large.input.packs.clear();large.input.expected.clear();MergeRebuildOperationReceipt emptyOperation;large.root->Rebuild(large.input.packs,nullptr,16,nullptr,&emptyOperation);auto empty=ReadBlockMergeInputFamily(large.root);UBlockMergeRegistry cold;
      const auto emptyPayload=empty.Current();const bool capacities=Payload(large)&&!full.Current().supported&&emptyPayload.supported&&emptyPayload.requested_heap_upper>cold.GetMutableSourceCertificate().Qualified()&&emptyPayload.requested_heap_upper<fullPayload&&emptyPayload.requested_heap_upper==large.root->GetMutableSourceCertificate().Qualified();
      check(capacities,"warm empty rebuild retains real capacity source rather than length or past peaks");report["capacity_history"]={{"full",fullPayload},{"empty_warm",emptyPayload.requested_heap_upper},{"empty_cold",cold.GetMutableSourceCertificate().Qualified()},{"operation_peak_not_used",emptyOperation.Qualified()},{"passed",capacities}};
      auto unknown=Prepare(path/"unknown");auto oldKnown=ReadBlockMergeInputFamily(unknown.root);BlockDefinition d;d.Name="unsupported_family_entry";d.DigGroups.max_load_factor(.5f);unknown.root->RegisterRuntimeBlock(d,{});auto unknownProfile=ReadBlockMergeInputFamily(unknown.root);const bool unknownGood=!unknown.root->GetMutableSourceCertificate().known&&!oldKnown.Current().supported&&!unknownProfile.Current().supported;
      auto denied=Prepare(path/"denied");auto prior=ReadBlockMergeInputFamily(denied.root);tail::Probe p;p.deny=true;p.target=MergeTailStep::BindingPublish;const MergeTailObserver observer{&p,tail::Probe::Before,tail::Probe::After};MergeRebuildOperationReceipt operation;bool threw=false,unknownAfter=false;
      {observation::Scope epoch;try{denied.root->Rebuild(denied.input.packs,nullptr,16,nullptr,&operation,nullptr,nullptr,nullptr,&observer);}catch(const std::bad_alloc &){threw=true;}unknownAfter=!denied.root->GetMutableSourceCertificate().known&&!prior.Current().supported;}
      denied.Retire();end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
      const bool refused=threw&&unknownAfter&&p.applied&&p.finished&&!p.denial_success&&p.denied_attempts==1&&end.refusals==1&&!operation.Qualified()&&!end.live&&!end.blocks;
      check(unknownGood&&refused,"unknown current lineage and real rebuild refusal cannot reuse a former known profile");report["actual_refusal"]={{"passed",refused},{"target_attempts",p.denied_attempts},{"refusal_requests",end.refusals},{"unknown",unknownAfter},{"whole_qualified",operation.Qualified()}};
      auto retry=Prepare(path/"retry");auto retried=ReadBlockMergeInputFamily(retry.root);const bool retryGood=Payload(retry)&&retried.Current().supported&&retried.Current().requested_heap_upper==retry.root->GetMutableSourceCertificate().Qualified();check(retryGood,"fresh exact owner retry restores current family source and payload");report["retry_source"]=Envelope(retried.Current());
      CatalogOwnerProfileBinding legacy;for(size_t i=0;i<static_cast<size_t>(CatalogOwnerRow::Count);++i)legacy.Cover(static_cast<CatalogOwnerRow>(i));for(size_t i=0;i<static_cast<size_t>(CatalogInputFamily::Count);++i)legacy.Supply(static_cast<CatalogInputFamily>(i),retried.Current());legacy.runtime_history_known=true;
      const auto counts=BoundCatalogOwnerSource(catalog_composition_fixture::OwnerCountProfile());const auto supplied=BindCatalogOwnerProfiles(counts,legacy,retried.Current(),0);CatalogSourcedInputProfiles partial;partial.Add(CatalogInputFamily::BlockMerge,retried);const auto actual=BindSourcedCatalogOwnerProfiles(counts,legacy,partial,retried.Current(),0);
      check(supplied.supported&&!supplied.overflow&&!actual.supported&&!actual.requested_heap_upper&&partial.CurrentFamilies()==4,"missing8 actual families cannot be replaced by legacy supplied maxima");report["binding"]={{"legacy_supported",supplied.supported},{"legacy_supplied_families",legacy.supplied_families},{"actual_family_mask",partial.CurrentFamilies()},{"actual_supported",actual.supported},{"actual_upper",actual.requested_heap_upper}};
      const auto overflow=ComposeBlockMergeInputPayload(SIZE_MAX,1,true,false),unsupported=ComposeBlockMergeInputPayload(1,1,false,false);check(overflow.overflow&&!overflow.supported&&!unsupported.supported,"source payload addition overflow refuses without a huge allocation");report["overflow"]={{"requested",overflow.requested_heap_upper},{"supported",overflow.supported},{"overflow",overflow.overflow}};
      bool noAllocation=false;observation::Counts noRequests;
      {observation::Scope epoch(0);auto a=ReadBlockMergeInputFamily(retry.root);CatalogSourcedInputProfiles local;const auto first=local.Add(CatalogInputFamily::BlockMerge,a),second=local.Add(CatalogInputFamily::BlockMerge,a);const auto now=a.Current();const auto joined=BindSourcedCatalogOwnerProfiles(counts,legacy,local,now,0);noRequests=observation::Snapshot();noAllocation=first==CatalogSourcedInputProfiles::Result::Added&&second==CatalogSourcedInputProfiles::Result::Alias&&now.supported&&!joined.supported&&noRequests.attempts==0&&noRequests.refusals==0&&noRequests.peak==0;}
      end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;check(noAllocation,"capture validation alias and binder metadata operations allocate zero ordinary requests");report["metadata_epoch"]={{"attempts",noRequests.attempts},{"refusals",noRequests.refusals},{"peak",noRequests.peak}};
      check(retired,"all isolated source metadata epochs retire every observed request");
      retry.Retire();unknown.Retire();large.Retire();mutated.Retire();other.Retire();
    }
    normal.Retire();
  }catch(const std::exception &error){report["exception"]=error.what();check(false,"fixture completed");}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_SCOPED_BLOCKMERGE_INPUT_FAMILY_OTHERS_OPEN";
  report["scope"]="Actual BlockMerge per-version current payload source only,implemented4/511. Other8 families and A02 remain OPEN. Full owner domain/object/control/admission A03/A04 and original S0-S6 remain mandatory.";
  std::ofstream out(output,std::ios::binary);out<<report.dump(2)<<'\n';out.close();return !out||failures?1:0;
}
} // namespace cutum::catalog_input_family_source_fixture
