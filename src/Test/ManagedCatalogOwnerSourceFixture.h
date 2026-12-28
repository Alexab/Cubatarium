#pragma once
#include "Test/ManagedCatalogDomSourceFixture.h"
#include "Diagnostics/MemoryAccounting/VisualLoaderSource.h"
#include <type_traits>
namespace cutum::managed_catalog_owner_source_fixture
{
using Json=nlohmann::json;namespace fs=std::filesystem;namespace prior=catalog_input_family_source_fixture;
using Owner=ManagedCatalogDocument;
inline void Write(const fs::path &path,const std::string &text)
{std::ofstream file(path,std::ios::binary|std::ios::trunc);file<<text;file.close();if(!file)throw std::runtime_error("write managed owner fixture");}
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path output(reportPath);if(fs::exists(output))return 1;
  Json report={{"schema","managed-catalog-owner-source.v1"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool good,const char *label){report["checks"].push_back({{"check",label},{"passed",good}});if(!good){++failures;if(!report.contains("first_failure"))report["first_failure"]=label;}};
  try
  {
    const auto folder=output.parent_path()/(output.stem().string()+"-owned-files");if(!fs::create_directory(folder))throw std::runtime_error("fresh managed owner root required");
    const auto file=folder/"rigid_model.json";const std::string text=R"({"parts":[{"id":"forelimb","texture":"body","size":[2,1,1]}],"other":{"q":[1,2,3]}})";Write(file,text);const auto expected=Json::parse(text);
    VisualLoaderSource load(VisualLoaderKind::Rigid);auto plain=load.ReadDocument(file,CatalogJsonKind::Definitions);
    check(plain&&*plain==expected,"ordinary visual document reading preserves payload");
    auto root=load.ReadManagedDocument(file,CatalogJsonKind::Definitions);check(root&&root->Data()==expected&&root->Path()==file,"managed visual document reading preserves payload and exact owned path");
    auto profile=ReadManagedFilesInputFamily(root,CatalogJsonKind::Definitions);const auto source=profile.Current();
    check(source.supported&&!source.overflow&&profile.InputFamily()==CatalogInputFamily::ManagedFiles,"actual private owner birth supplies ManagedFiles source for this selected document");
    report["normal_source"]=prior::Envelope(source);report["layout"]={{"document",sizeof(CatalogJsonDocument)},{"sax",sizeof(detail::CatalogJsonSax)},{"retained_stack",sizeof(detail::CatalogJsonRetainedSource)},{"owner",sizeof(Owner)},{"factory",sizeof(std::_Ref_count_obj2<Owner>)},{"version_source",sizeof(CatalogInputVersionSource)},{"source_frame",sizeof(CatalogSourcedInputProfiles)}};
    if(source.supported&&!source.overflow)
    {
      constexpr size_t factory=sizeof(std::_Ref_count_obj2<Owner>);bool retired=true;std::shared_ptr<const Owner> made;CatalogInputVersionSource observed;observation::Counts built;
      std::istringstream input(text);
      {observation::Scope epoch;made=Owner::ReadStream(input,fs::path(file),CatalogJsonKind::Definitions);observed=ReadManagedFilesInputFamily(made,CatalogJsonKind::Definitions);built=observation::Snapshot();}
      const auto current=observed.Current();check(made->Data()==expected&&current.supported&&current.requested_heap_upper+factory==built.live,"immutable DOM retirement path and owned native path equal retained requests plus factory block");
      report["constructed"]={{"source",prior::Envelope(current)},{"live_observed",built.live},{"factory",factory},{"requests",built.attempts}};
      made.reset();observed={};auto end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
      Write(file,R"({"parts":[{"id":"hindlimb"}]})");auto next=load.ReadManagedDocument(file,CatalogJsonKind::Definitions);auto nextProfile=ReadManagedFilesInputFamily(next,CatalogJsonKind::Definitions);
      check(root->Data()==expected&&next->Data().at("parts").at(0).at("id")=="hindlimb"&&profile.Current().supported&&nextProfile.Current().supported&&profile.ObjectIdentity()!=nextProfile.ObjectIdentity(),"old and new immutable owners preserve independent source versions");Write(file,text);
      CatalogSourcedInputProfiles aliases;aliases.Add(CatalogInputFamily::ManagedFiles,profile);const bool alias=aliases.Add(CatalogInputFamily::ManagedFiles,profile)==CatalogSourcedInputProfiles::Result::Alias&&aliases.CurrentFamilies()==32;
      CatalogSourcedInputProfiles wrongFamily;const bool wrong=wrongFamily.Add(CatalogInputFamily::FeaturesRefs,profile)==CatalogSourcedInputProfiles::Result::Rejected&&wrongFamily.CurrentFamilies()==0;
      check(alias&&wrong,"exact owner aliases deduplicate and wrong expected family refuses");
      auto falseControl=std::shared_ptr<const Owner>(root.get(),[](const Owner*){});auto wrongStamp=profile.Stamp();++wrongStamp.revision;
      const bool badControl=!ReadManagedFilesInputFamily(falseControl,CatalogJsonKind::Definitions).Current().supported;
      const bool badKind=!ReadManagedFilesInputFamily(root,CatalogJsonKind::Refs).Current().supported;const bool badVersion=!profile.Current(wrongStamp).supported;
      check(badControl&&badKind&&badVersion,"wrong control and wrong expected kind or version refuse");report["identity_controls"]={{"wrong_control",badControl},{"wrong_kind",badKind},{"wrong_version",badVersion}};
      std::istringstream tailInput(text);bool expired=false;size_t tailBytes=0;
      {observation::Scope epoch;made=Owner::ReadStream(tailInput,fs::path(file),CatalogJsonKind::Definitions);observed=ReadManagedFilesInputFamily(made,CatalogJsonKind::Definitions);}
      made.reset();expired=!observed.Current().supported;tailBytes=observation::Snapshot().live;observed={};end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
      check(expired&&tailBytes==factory,"expired owner invalidates source and weak metadata retains no payload");report["weak_tail"]={{"expired",expired},{"retained_factory_only",tailBytes},{"factory",factory}};
      report["capacity_cases"]=Json::array();bool capacities=true;
      for(int which=0;which<4;++which){const std::string payload=which==0?"{}":which==1?"null":which==2?"\xEF\xBB\xBF{\"x\":\"\\uD83D\\uDE03\"}":"{\"x\":"+std::string(1024,'[')+"0"+std::string(1024,']')+",\"x\":false}";
        std::istringstream stream(payload);size_t nativeCapacity=0;observation::Counts count;
        {observation::Scope epoch;std::wstring native;if(which==3)native.reserve(8193);native=L"owned-origin.json";nativeCapacity=native.capacity();made=Owner::ReadStream(stream,fs::path(std::move(native)),CatalogJsonKind::Definitions);observed=ReadManagedFilesInputFamily(made,CatalogJsonKind::Definitions);count=observation::Snapshot();}
        const auto now=observed.Current();const bool good=now.supported&&now.requested_heap_upper+factory==count.live&&made->Path().native().capacity()==nativeCapacity&&made->Data()==Json::parse(payload);capacities=capacities&&good;
        report["capacity_cases"].push_back({{"case",which},{"pass",good},{"source",prior::Envelope(now)},{"live_observed",count.live},{"path_capacity",nativeCapacity}});
        made.reset();observed={};end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;}
      check(capacities,"deep and spare native path capacity remain exact");
      // The final ordinary request is the actual owner/control coallocation,
      // made only after ParseAndCloseCatalogFileJson has returned.
      std::ifstream baseline(file,std::ios::binary);size_t attempts=0;
      {observation::Scope epoch;made=Owner::ReadAndCloseFile(baseline,file,CatalogJsonKind::Definitions);attempts=observation::Snapshot().attempts;}
      made.reset();end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
      std::ifstream denied(file,std::ios::binary);auto preserved=root;bool refused=false;observation::Counts deniedCounts;
      {observation::Scope epoch(attempts?attempts-1:0);try{preserved=Owner::ReadAndCloseFile(denied,file,CatalogJsonKind::Definitions);}catch(const std::bad_alloc&){refused=true;}deniedCounts=observation::Snapshot();}
      end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
      const bool refusedGood=attempts>0&&refused&&deniedCounts.refusals==1&&deniedCounts.max_request>=factory&&!denied.is_open()&&preserved==root&&profile.Current().supported&&!end.live&&!end.blocks;
      check(refusedGood,"real last factory allocation refusal preserves prior owner and closes file");
      std::ifstream retry(file,std::ios::binary);bool retryGood=false;
      {observation::Scope epoch;made=Owner::ReadAndCloseFile(retry,file,CatalogJsonKind::Definitions);retryGood=made->Data()==expected&&ReadManagedFilesInputFamily(made,CatalogJsonKind::Definitions).Current().supported&&!retry.is_open()&&observation::Snapshot().attempts==attempts;}
      made.reset();end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
      check(retryGood,"fresh identical owner retry restores exact source");report["refusal"]={{"baseline_requests",attempts},{"offset",attempts?attempts-1:0},{"passed",refusedGood},{"previous_owner_preserved",preserved==root},{"file_closed",!denied.is_open()},{"retry",retryGood}};
      const auto before=GetVisualFileBuffers();const bool missing=!load.ReadManagedDocument(folder/"missing.json",CatalogJsonKind::Definitions);Write(file,"{\"broken\":[");bool malformed=false;
      try{(void)load.ReadManagedDocument(file,CatalogJsonKind::Definitions);}catch(const Json::exception&){malformed=true;}
      const auto after=GetVisualFileBuffers();check(missing&&malformed&&after.active==before.active&&after.activeBufferBytes==before.activeBufferBytes&&after.closed==before.closed+1,"missing and malformed files close without a qualified owner");Write(file,text);
      observation::Counts metadata;bool known=false;
      {observation::Scope epoch(0);auto captured=ReadManagedFilesInputFamily(root,CatalogJsonKind::Definitions);CatalogSourcedInputProfiles frame;frame.Add(CatalogInputFamily::ManagedFiles,captured);known=captured.Current().supported&&frame.CurrentFamilies()==32;metadata=observation::Snapshot();}
      end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;check(known&&!metadata.attempts,"metadata capture and validation issue zero requests");report["metadata_requests"]=metadata.attempts;
      constexpr bool readOnly=std::is_same_v<decltype(std::declval<Owner&>().Data()),const Json&>&&std::is_same_v<decltype(std::declval<Owner&>().Path()),const fs::path&>;
      check(readOnly&&!std::is_default_constructible_v<Owner>&&!std::is_copy_constructible_v<Owner>&&!std::is_move_constructible_v<Owner>&&!std::is_constructible_v<Owner,CatalogJsonDocument,fs::path,NameStorageEnvelope,CatalogJsonKind>,"mutable legacy document cannot fabricate an immutable owner birth");
      check(sizeof(CatalogJsonDocument)==40&&sizeof(detail::CatalogJsonSax)==136&&sizeof(detail::CatalogJsonRetainedSource)==32,"SAX136 and Document40 contracts remain unchanged");
      check(retired,"all isolated owner and weak tail epochs retire every request");
    }
  }catch(const std::exception &error){report["exception"]=error.what();check(false,"fixture completed");}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_SCOPED_MANAGED_OWNER_RIGID_PATH_ONLY";
  report["scope"]="Actual immutable owner/root/path/control source and rigid loader path only. Legacy managed callers remain unmigrated;ManagedFiles and A02 OPEN. Accepted family count2/9 mask6 remains unchanged;selected managed input source bit32 does not prove all owner admission.";
  std::ofstream out(output,std::ios::binary);out<<report.dump(2)<<'\n';out.close();return !out||failures?1:0;
}
} // namespace cutum::managed_catalog_owner_source_fixture
