#pragma once
#include "Test/ManagedCatalogOwnerSourceFixture.h"
namespace cutum::managed_files_family_qualification_fixture
{
using Json=nlohmann::json;namespace fs=std::filesystem;namespace prior=catalog_input_family_source_fixture;
inline NameStorageEnvelope SumSelected(const CatalogOwnerProfileBinding &binding,uint64_t mask)
{
  NameStorageEnvelope sum{0,true,false};
  for(size_t i=0;i<9;++i)if(mask&(uint64_t{1}<<i)){
    const auto &v=binding.families[i];detail::AddCatalogJsonSource(sum,{v.requested_heap_upper,v.supported,v.overflow});}
  return sum;
}
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path output(reportPath);if(fs::exists(output))return 1;
  Json report={{"schema","managed-files-family-qualification.v1"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool good,const char *label){report["checks"].push_back({{"check",label},{"passed",good}});if(!good){++failures;if(!report.contains("first_failure"))report["first_failure"]=label;}};
  try
  {
    const auto folder=output.parent_path()/(output.stem().string()+"-owned-files");if(!fs::create_directory(folder))throw std::runtime_error("fresh joint family root required");
    const auto path=folder/"managed.json";const std::string text=R"({"purpose":"managed-family","parts":[{"id":"forelimb","size":[2,1,1]}]})";
    managed_catalog_owner_source_fixture::Write(path,text);VisualLoaderSource load(VisualLoaderKind::Rigid);
    auto root=load.ReadManagedDocument(path,CatalogJsonKind::Definitions);const bool ordinary=root&&root->Path()==path&&root->Data()==Json::parse(text);
    if(!ordinary)throw std::runtime_error("ordinary managed input semantics failed");report["ordinary_payload_preserved"]=ordinary;
    UBlockingWorkPump::Clear();auto merge=prior::Prepare(folder/"merge");if(!prior::Payload(merge))throw std::runtime_error("ordinary merge input semantics failed");
    const auto features=UObjectFeatureConfigStorage::GetInputSourceSnapshot();const auto refs=UWorldGenRefs::GetInputSourceSnapshot();
    auto mergeSource=ReadBlockMergeInputFamily(merge.root);auto featureSource=ReadFeaturesRefsInputFamily(features,refs);auto managed=ReadManagedFilesInputFamily(root,CatalogJsonKind::Definitions);
    if(!mergeSource.Current().supported||!featureSource.Current().supported)throw std::runtime_error("previous two sources unavailable");
    CatalogSourcedInputProfiles selected;selected.Add(CatalogInputFamily::BlockMerge,mergeSource);selected.Add(CatalogInputFamily::FeaturesRefs,featureSource);
    const bool managedKnown=managed.Current().supported;if(managedKnown)selected.Add(CatalogInputFamily::ManagedFiles,managed);
    const auto maskBefore=selected.CurrentFamilies();CatalogOwnerProfileBinding before;selected.SupplyCurrent(before);const auto bytesBefore=SumSelected(before,maskBefore);
    const auto alias=managedKnown?selected.Add(CatalogInputFamily::ManagedFiles,managed):CatalogSourcedInputProfiles::Result::Rejected;
    CatalogOwnerProfileBinding after;selected.SupplyCurrent(after);const auto mask=selected.CurrentFamilies();const auto bytesAfter=SumSelected(after,mask);
    NameStorageEnvelope actual{0,true,false};for(const auto &p:{mergeSource.Current(),featureSource.Current(),managed.Current()})if(p.supported)detail::AddCatalogJsonSource(actual,{p.requested_heap_upper,p.supported,p.overflow});
    check(maskBefore==38&&mask==38&&alias==CatalogSourcedInputProfiles::Result::Alias&&bytesBefore.supported&&bytesAfter.supported&&
          !actual.overflow&&bytesBefore.requested==bytesAfter.requested&&bytesAfter.requested==actual.requested,
          "J01 actual three-family frame38 deduplicates exact aliases without extra payload");
    report["joint"]={{"actual_mask",mask},{"managed_source_bit",managedKnown?32:0},{"all",511},{"before_alias",bytesBefore.requested},{"after_alias",bytesAfter.requested},{"actual_current_sum",actual.requested},{"alias",alias==CatalogSourcedInputProfiles::Result::Alias}};
    // Deliberately complete legacy scalar declarations cannot stand in for
    // missing typed inputs. This is a binder negative control,not a census or
    // acceptance of the actual live-owner population (A03/A04).
    CatalogOwnerProfileBinding legacy;for(size_t i=0;i<static_cast<size_t>(CatalogOwnerRow::Count);++i)legacy.Cover(static_cast<CatalogOwnerRow>(i));
    for(size_t i=0;i<9;++i)legacy.Supply(static_cast<CatalogInputFamily>(i),mergeSource.Current());legacy.runtime_history_known=true;
    const auto counts=BoundCatalogOwnerSource(catalog_composition_fixture::OwnerCountProfile());
    const RetainedCatalogEnvelope actualUnion{actual.requested,0,actual.supported&&!actual.overflow,actual.overflow};
    auto projected=legacy;bool sourceOverflow=false;const bool allSupplied=selected.SupplyCurrent(projected,&sourceOverflow);
    const auto bound=BindSourcedCatalogOwnerProfiles(counts,legacy,selected,actualUnion,0);
    check(legacy.supplied_families==511&&!allSupplied&&projected.supplied_families==mask&&!sourceOverflow&&!bound.supported&&!bound.requested_heap_upper,
          "J02 legacy maxima cannot substitute missing six actual input families");
    report["missing"]={{"legacy_mask",legacy.supplied_families},{"actual_projected_mask",projected.supplied_families},{"all_supplied",allSupplied},{"supported",bound.supported},{"upper",bound.requested_heap_upper}};
    auto falseControl=std::shared_ptr<const ManagedCatalogDocument>(root.get(),[](const ManagedCatalogDocument*){});
    const std::array<CatalogInputVersionSource,4> unknown={CatalogInputVersionSource{},ReadManagedFilesInputFamily(falseControl,CatalogJsonKind::Definitions),ReadManagedFilesInputFamily(root,CatalogJsonKind::Refs),mergeSource};
    bool unknownRejected=true;for(const auto &p:unknown){CatalogSourcedInputProfiles bad;unknownRejected=unknownRejected&&bad.Add(CatalogInputFamily::ManagedFiles,p)==CatalogSourcedInputProfiles::Result::Rejected&&bad.CurrentFamilies()==0;}
    auto wrong=managed.Stamp();++wrong.revision;const bool versionRejected=!managed.Current(wrong).supported;
    check(unknownRejected&&versionRejected&&selected.CurrentFamilies()==mask,"J03 unknown controls kinds and versions cannot supply ManagedFiles bit32");
    report["unknown"]={{"rejected_inputs",unknownRejected?4:0},{"wrong_version_rejected",versionRejected},{"selected_mask_preserved",selected.CurrentFamilies()==mask}};
    RetainedCatalogEnvelope overflow;CatalogCandidateEnvelope overflowBound;observation::Counts metadata;
    {observation::Scope epoch(0);overflow=ComposeBlockMergeInputPayload(SIZE_MAX,1,true,false);overflowBound=BindSourcedCatalogOwnerProfiles(counts,legacy,selected,actualUnion,SIZE_MAX,true,true);metadata=observation::Snapshot();}
    check(overflow.overflow&&!overflow.supported&&overflowBound.overflow&&!overflowBound.supported&&!overflowBound.requested_heap_upper&&!metadata.attempts,
          "J04 checked source overflow propagates refusal without large allocation");
    report["overflow"]={{"checked_add",overflow.overflow},{"checked_supported",overflow.supported},{"binding_overflow",overflowBound.overflow},{"binding_supported",overflowBound.supported},{"binding_upper",overflowBound.requested_heap_upper},{"actual_requests",metadata.attempts}};
    report["layout"]={{"version_source",sizeof(CatalogInputVersionSource)},{"source_frame",sizeof(CatalogSourcedInputProfiles)},{"document",sizeof(CatalogJsonDocument)},{"sax",sizeof(detail::CatalogJsonSax)}};merge.Retire();
  }catch(const std::exception &error){report["exception"]=error.what();check(false,"fixture completed");}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_SCOPED_MANAGEDFILES_FAMILY";
  report["scope"]="Original A02 per-typed-input ManagedFiles qualification only:three accepted sources mask38/511 if J01-J04 PASS. A02,missing6 source families,all18 live owner rows/default admission/C05/C06/E12 and full S0-S6 remain OPEN.";
  std::ofstream out(output,std::ios::binary);out<<report.dump(2)<<'\n';out.close();return !out||failures?1:0;
}
} // namespace cutum::managed_files_family_qualification_fixture
