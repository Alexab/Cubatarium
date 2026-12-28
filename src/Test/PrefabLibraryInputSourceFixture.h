#pragma once
#include "Test/PackRegistryInputSourceFixture.h"
#include "Test/PrefabCompositionFixture.h"
#include "Diagnostics/MemoryAccounting/PrefabPublicationHistory.h"
#include "Diagnostics/MemoryAccounting/LiveCatalogCharge.h"
namespace cutum::prefab_library_input_source_fixture
{
using Json=nlohmann::json;namespace fs=std::filesystem;namespace pf=prefab_composition_fixture;namespace prior=catalog_input_family_source_fixture;
struct Measured {bool exact{},retired{},weak{};size_t live{},factory{},attempts{},definitions{};RetainedCatalogEnvelope source;};
inline Measured Observe(const fs::path &path,const std::vector<ResourcePackManifest> &packs,UBlockRegistry &registry)
{
  std::shared_ptr<UObjectLibrary> library;CatalogInputVersionSource profile;observation::Counts count;
  {observation::Scope epoch;library=std::make_shared<UObjectLibrary>();library->LoadMerged(path,packs,registry);profile=ReadPrefabLibraryInputFamily(library);count=observation::Snapshot();}
  Measured m;m.source=profile.Current();m.live=count.live;m.attempts=count.attempts;m.definitions=library->GetInputFamilySourceSnapshot().definitions;
  m.factory=sizeof(std::_Ref_count_obj2<UObjectLibrary>)+m.definitions*sizeof(std::_Ref_count_obj2<WorldObjectDefinition>);
  m.exact=m.source.supported&&!m.source.overflow&&m.source.requested_heap_upper+m.factory==m.live;
  library.reset();m.weak=!profile.Current().supported&&observation::Snapshot().live==sizeof(std::_Ref_count_obj2<UObjectLibrary>);
  profile={};const auto end=observation::Snapshot();m.retired=!end.live&&!end.blocks;return m;
}
inline Json Receipt(const Measured &m)
{return {{"pass",m.exact&&m.retired&&m.weak},{"source",prior::Envelope(m.source)},{"live_observed",m.live},{"factory",m.factory},{"definitions",m.definitions},{"attempts",m.attempts},{"weak_factory_only",m.weak},{"retired",m.retired}};}
inline int History(const char *reportPath)
{
  using H=PrefabPublicationHistory;
  const fs::path path(reportPath);
  if(fs::exists(path))return 2;
  Json report;
  auto require=[](bool pass,const char *label){if(!pass)throw std::runtime_error(label);};
  try
  {
    CubatariumSetSuppressErrorDialogs(true);
    const auto folder=path.parent_path()/(path.stem().string()+"-objects");
    require(fs::create_directory(folder),"fresh fixture");
    pf::Write(folder/"item.json",pf::RichObject(0));
    auto defs=std::make_shared<UBlockDefinitionStorage>();pf::Define(*defs,101);
    UBlockRegistry registry(nullptr,defs);
    require(!H::Read().revision,"absent observer");
    H::Sample last;
    {
      H history(2);
      auto library=std::make_shared<UObjectLibrary>();
      library->LoadMerged(folder,{},registry);
      auto first=library->GetInputSourceSnapshot("item");
      const auto a=ReadPrefabDefinitionInputFamily(first).Current();
      const auto empty=H::Read();
      require(a.supported&&a.requested_heap_upper&&empty.Current()&&!empty.count&&
          library->Get("item")==first.root.get(),"current aliases");
      auto alias=first.root;
      library->LoadMerged(folder,{},registry);
      const auto one=H::Read();
      require(!empty.Current()&&one.Current()&&one.count==1&&one.total==a.requested_heap_upper,
          "reload counts old definition once");
      first={};alias.reset();
      require(one.Current(),"TLS keeps old definition");
      auto second=library->GetInputSourceSnapshot("item");
      const auto b=ReadPrefabDefinitionInputFamily(second).Current();
      library->RebindBlockIds(registry);
      require(one.Current()&&library->GetShared("item")==second.root,"no-op binding");
      pf::Define(*defs,201,false);registry.Reload();library->RebindBlockIds(registry);
      const auto refs=second.root.use_count();
      H::Sample two;
      size_t attempts{};
      {observation::Scope deny(0);two=H::Read();attempts=observation::Snapshot().attempts;}
      require(!one.Current()&&b.supported&&two.Current()&&two.count==2&&two.total==one.total+b.requested_heap_upper&&
          two.largest==std::max(one.total,b.requested_heap_upper)&&!attempts&&refs==second.root.use_count()&&
          two.weakReserve==2*two.factory&&two.factory==sizeof(std::_Ref_count_obj2<WorldObjectDefinition>),"rebind and passive query");
      UObjectLibrary::ReleaseThreadRead();
      require(!two.Current()&&H::Read().total==b.requested_heap_upper,"TLS release");
      auto third=library->GetInputSourceSnapshot("item");
      const auto c=ReadPrefabDefinitionInputFamily(third).Current();
      LiveCatalogCharge live;
      live.known=true;
      live.factories=1;
      live.libraryFactory=sizeof(std::_Ref_count_obj2<UObjectLibrary>);
      live.prefabFactory=two.factory;
      live.prefabCount=library->GetInputFamilySourceSnapshot().definitions;
      live.retiredCount=H::Read().count;
      live.retiredPayload=H::Read().total;
      const auto priorCharge=live.Total();
      require(live.prefabCount==1 && live.retiredCount==1 &&
          priorCharge==1+live.libraryFactory+2*two.factory+b.requested_heap_upper,"distinct active and retired objects");
      library.reset();
      const auto escaped=H::Read();
      require(c.supported&&escaped.count==2&&escaped.total==b.requested_heap_upper+c.requested_heap_upper,"library teardown");
      live.prefabCount=0;
      live.retiredCount=escaped.count;
      live.retiredPayload=escaped.total;
      require(live.Total()==priorCharge+c.requested_heap_upper,"escaped definition replaces active charge");
      second={};third={};
      last=H::Read();
      require(last.Current()&&!last.count&&!last.total&&!last.largest,"last reader release");
      report={{"before",priorCharge},{"after",live.Total()},{"library_factory",live.libraryFactory},
              {"reload",one.total},{"rebind",b.requested_heap_upper},{"combined",two.total},
              {"escaped",escaped.total},{"factory",two.factory},{"query_attempts",attempts},{"end",last.total}};
    }
    require(!last.Current(),"closed interval");
    {
      H tiny(1);
      UObjectLibrary library;
      library.LoadMerged(folder,{},registry);auto x=library.GetShared("item");
      library.LoadMerged(folder,{},registry);auto y=library.GetShared("item");
      require(H::Read().count==1,"one observed slot");
      library.LoadMerged(folder,{},registry);auto z=library.GetShared("item");
      require(!H::Read().revision&&x&&y&&z&&x!=y&&y!=z&&x!=z,"overflow preserves publications");
    }
    report["overflow_rejected"]=true;report["status"]="PASS";
  }
  catch(const std::exception &e){report["status"]="FAIL";report["exception"]=e.what();}
  std::ofstream out(path);out<<report.dump(2);out.close();return out&&report["status"]=="PASS"?0:1;
}
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path output(reportPath);if(fs::exists(output))return 1;
  Json report={{"schema","prefab-library-input-source.v1"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool good,const char *label){report["checks"].push_back({{"check",label},{"passed",good}});if(!good){++failures;if(!report.contains("first_failure"))report["first_failure"]=label;}};
  try
  {
    CubatariumSetSuppressErrorDialogs(true);const auto folder=output.parent_path()/(output.stem().string()+"-owned-files");if(!fs::create_directory(folder))throw std::runtime_error("fresh prefab source root required");
    const auto old=folder/"old",replacement=folder/"new",empty=folder/"empty";fs::create_directory(empty);
    auto other=pf::RichObject(4);other["blocks"].push_back({{"dx",0},{"dy",0},{"dz",0},{"type",std::string(79,'u')}});
    pf::Write(old/"item.json",pf::RichObject(0));auto stable=pf::Object(2);stable["blocks"][0]["type"]="fixed";pf::Write(old/"stable.json",stable);pf::Write(old/"other.json",other);pf::Write(replacement/"item.json",pf::RichObject(7));
    auto defs=std::make_shared<UBlockDefinitionStorage>();pf::Define(*defs,101);UBlockRegistry registry(nullptr,defs);auto library=std::make_shared<UObjectLibrary>();auto emptyProfile=ReadPrefabLibraryInputFamily(library);const bool emptyKnown=emptyProfile.Current().supported;
    library->LoadMerged(old,{},registry);auto first=library->GetInputSourceSnapshot("item");const auto original=pf::Payload(*first.root);
    check(pf::OldValues(*library,101)&&first.root->Tags.size()==2&&first.root->anchor==glm::ivec3(3,4,5),"ordinary prefab load preserves complete definition semantics");
    library->LoadMerged(old,{},registry);auto current=library->GetInputSourceSnapshot("item");check(pf::OldValues(*library,101)&&pf::Payload(*current.root)==original,"repeated ordinary prefab load preserves complete definition semantics");
    auto index=ReadPrefabLibraryInputFamily(library);auto definition=ReadPrefabDefinitionInputFamily(current);const auto source=index.Current();
    UBlockingWorkPump::Clear();auto merge=prior::Prepare(folder/"merge");VisualLoaderSource visual(VisualLoaderKind::Rigid);pack_registry_input_source_fixture::MakeInput(folder/"pack",true);auto document=visual.ReadManagedDocument(folder/"pack/pack.json",CatalogJsonKind::Pack);
    CatalogSourcedInputProfiles selected;selected.Add(CatalogInputFamily::BlockMerge,ReadBlockMergeInputFamily(merge.root));selected.Add(CatalogInputFamily::FeaturesRefs,ReadFeaturesRefsInputFamily(UObjectFeatureConfigStorage::GetInputSourceSnapshot(),UWorldGenRefs::GetInputSourceSnapshot()));
    selected.Add(CatalogInputFamily::ManagedFiles,ReadManagedFilesInputFamily(document,CatalogJsonKind::Pack));selected.Add(CatalogInputFamily::PackRegistry,ReadPackRegistryInputFamily(UWorldGenPack::GetInputSourceSnapshot()));if(source.supported)selected.Add(CatalogInputFamily::PrefabLibrary,index);
    check(source.supported&&definition.Current().supported&&selected.CurrentFamilies()==47,"actual load births supply PrefabLibrary source for current index and escaped definition");
    report["normal_source"]=prior::Envelope(source);report["definition_source"]=prior::Envelope(definition.Current());report["prefab_source_bit"]=source.supported?8:0;report["combined_actual_mask"]=selected.CurrentFamilies();
    if(source.supported&&definition.Current().supported)
    {
      bool retired=true;check(emptyKnown&&!emptyProfile.Current().supported,"empty library index has a known current source");
      const auto measured=Observe(old,{},registry);retired=retired&&measured.retired;
      check(measured.exact&&measured.weak&&measured.definitions==3,"actual index data and default factory terms equal retained requests");report["constructed"]=Receipt(measured);
      std::shared_ptr<UObjectLibrary> transient;CatalogInputSourcePublication<WorldObjectDefinition> escaped;CatalogInputVersionSource escapedSource,transientIndex;
      {observation::Scope epoch;transient=std::make_shared<UObjectLibrary>();transient->LoadMerged(old,{},registry);escaped=transient->GetInputSourceSnapshot("item");escapedSource=ReadPrefabDefinitionInputFamily(escaped);transientIndex=ReadPrefabLibraryInputFamily(transient);}
      transient->LoadMerged(replacement,{},registry);const bool oldEscaped=escapedSource.Current().supported&&pf::Payload(*escaped.root)==original&&!transientIndex.Current().supported;
      transient.reset();const auto escapedBody=escapedSource.Current();const size_t escapedExpected=sizeof(std::_Ref_count_obj2<UObjectLibrary>)+sizeof(std::_Ref_count_obj2<WorldObjectDefinition>)+escapedBody.requested_heap_upper;
      const bool escapeExact=oldEscaped&&escapedBody.supported&&observation::Snapshot().live==escapedExpected;escaped.root.reset();escaped.source={};const bool escapeExpired=!escapedSource.Current().supported;escapedSource={};transientIndex={};auto end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
      check(escapeExact&&escapeExpired,"escaped immutable definition keeps its own source after reload and library retirement");
      pf::Define(*defs,201,false);registry.Reload();library->RebindBlockIds(registry);auto rebound=library->GetInputSourceSnapshot("item");auto reboundSource=ReadPrefabDefinitionInputFamily(rebound);auto reboundIndex=ReadPrefabLibraryInputFamily(library);
      auto expectedRebind=original;expectedRebind["blocks"][0]["id"]=201;expectedRebind["blocks"][1]["id"]=BLOCK_AIR;
      check(!index.Current().supported&&definition.Current().supported&&reboundSource.Current().supported&&reboundIndex.Current().supported&&pf::Payload(*current.root)==original&&pf::Payload(*rebound.root)==expectedRebind,"rebind copies declare fresh capacities and preserve prior escaped definitions");
      observation::Counts noop;const auto revision=library->GetInputFamilySourceSnapshot().revision;
      {observation::Scope epoch(0);library->RebindBlockIds(registry);noop=observation::Snapshot();}
      end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;check(!noop.attempts&&library->GetInputFamilySourceSnapshot().revision==revision&&reboundIndex.Current().supported,"no op rebind preserves revision and allocates zero requests");report["noop_requests"]=noop.attempts;
      pf::Define(*defs,101);registry.Reload();const auto overlay=folder/"overlay";pf::Write(overlay/"item.json",pf::RichObject(0));pf::Write(overlay/"imported/item.json",pf::RichObject(3));pf::Write(overlay/"user/item.json",pf::RichObject(9));
      const auto over=Observe(overlay,{},registry);retired=retired&&over.retired;
      check(over.exact&&over.definitions==1,"duplicate overlay replacement counts only the current definition payload");report["overlay"]=Receipt(over);
      std::shared_ptr<UObjectLibrary> diagnosticLibrary;CatalogInputVersionSource diagnosticProfile;observation::Counts diagnosticCount;
      {observation::Scope epoch;diagnosticLibrary=std::make_shared<UObjectLibrary>();diagnosticLibrary->LoadMerged(old,{},registry);}
      pf::Define(*defs,201,false);registry.Reload();observation::State.active=true;diagnosticLibrary->RebindBlockIds(registry);observation::State.active=false;
      diagnosticProfile=ReadPrefabLibraryInputFamily(diagnosticLibrary);diagnosticCount=observation::Snapshot();const auto diagnosticBody=diagnosticProfile.Current();
      const size_t diagnosticFactory=sizeof(std::_Ref_count_obj2<UObjectLibrary>)+3*sizeof(std::_Ref_count_obj2<WorldObjectDefinition>);
      const bool diagExact=diagnosticBody.supported&&diagnosticBody.requested_heap_upper+diagnosticFactory==diagnosticCount.live;
      diagnosticLibrary.reset();diagnosticProfile={};end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
      check(diagExact,"diagnostic insertion copy and dedup retain exact current backing");report["diagnostic"]={{"source",prior::Envelope(diagnosticBody)},{"live_observed",diagnosticCount.live},{"factory",diagnosticFactory},{"pass",diagExact}};
      auto copied=current;copied.root=std::make_shared<WorldObjectDefinition>(*current.root);auto swapped=current;swapped.source=rebound.source;auto falseControl=current;falseControl.root=std::shared_ptr<const WorldObjectDefinition>(current.root.get(),[](const WorldObjectDefinition*){});auto wrongStamp=reboundIndex.Stamp();++wrongStamp.revision;
      const bool badCopy=!ReadPrefabDefinitionInputFamily(copied).Current().supported,badSwap=!ReadPrefabDefinitionInputFamily(swapped).Current().supported,badControl=!ReadPrefabDefinitionInputFamily(falseControl).Current().supported,badVersion=!reboundIndex.Current(wrongStamp).supported;
      check(badCopy&&badSwap&&badControl&&badVersion,"unfed definition copies swapped birth records wrong controls and versions refuse");report["identity_controls"]={{"copy",badCopy},{"swapped",badSwap},{"control",badControl},{"version",badVersion}};
      CatalogSourcedInputProfiles aliases;auto now=ReadPrefabLibraryInputFamily(library);aliases.Add(CatalogInputFamily::PrefabLibrary,now);const bool alias=aliases.Add(CatalogInputFamily::PrefabLibrary,now)==CatalogSourcedInputProfiles::Result::Alias&&aliases.CurrentFamilies()==8;
      const auto fakeIndex=ReadPrefabLibraryInputFamily(std::shared_ptr<const UObjectLibrary>(library.get(),[](const UObjectLibrary*){}));const bool conflict=aliases.Add(CatalogInputFamily::PrefabLibrary,fakeIndex)==CatalogSourcedInputProfiles::Result::Rejected&&aliases.CurrentFamilies()==0;
      check(alias&&conflict,"exact aliases deduplicate and conflicting index controls refuse");
      Json refusals=Json::array();
      for(int route=0;route<2;++route){pf::Define(*defs,101);registry.Reload();auto target=std::make_shared<UObjectLibrary>();target->LoadMerged(old,{},registry);if(route==1){pf::Define(*defs,201,false);registry.Reload();}
        const auto operation=[&]{if(route==0)target->LoadMerged(replacement,{},registry);else target->RebindBlockIds(registry);};size_t attempts=0;
        {observation::Scope epoch;operation();attempts=observation::Snapshot().attempts;}
        target.reset();end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
        pf::Define(*defs,101);registry.Reload();target=std::make_shared<UObjectLibrary>();target->LoadMerged(old,{},registry);const auto before=pf::Snapshot(*target);const auto beforeSource=ReadPrefabLibraryInputFamily(target);if(route==1){pf::Define(*defs,201,false);registry.Reload();}
        bool threw=false;{observation::Scope epoch(attempts?attempts-1:0);try{operation();}catch(const std::bad_alloc&){threw=true;}}
        end=observation::Snapshot();const bool preserved=pf::Same(*target,before)&&beforeSource.Current().supported;const bool denied=attempts>0&&threw&&end.refusals==1&&preserved&&!end.live&&!end.blocks;retired=retired&&!end.live&&!end.blocks;
        {observation::Scope epoch;operation();}
        const auto afterSource=ReadPrefabLibraryInputFamily(target);const bool retry=afterSource.Current().supported&&target->GetShared("item")->voxels[0].Id==(route==0?101:201);target.reset();end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;
        check(denied&&retry,route==0?"real final load request refusal preserves prior source index and exact retry":"real final rebind request refusal preserves prior source index and exact retry");
        refusals.push_back({{"route",route},{"baseline_requests",attempts},{"offset",attempts?attempts-1:0},{"passed",denied},{"preserved",preserved},{"retry",retry}});}
      report["refusals"]=refusals;pf::Define(*defs,101);registry.Reload();
      const auto longType=std::string(81,'b');{const auto catalog=defs->GetCatalogSnapshot();auto rows=catalog->ById;auto names=catalog->NameToId;BlockDefinition row;row.Id=301;row.Name=longType;rows[row.Id]=row;names[row.Name]=row.Id;defs->ReplaceAll(std::move(rows),std::move(names));registry.Reload();}
      auto wide=pf::RichObject(0);wide["tags"]=Json::array();for(size_t i=0;i<257;++i)wide["tags"].push_back("tag_"+std::to_string(i)+std::string(65,'t'));
      wide["blocks"]=Json::array();for(int i=0;i<513;++i)wide["blocks"].push_back({{"dx",i},{"dy",0},{"dz",0},{"type",longType}});pf::Write(folder/"wide/wide.json",wide);
      const auto large=Observe(folder/"wide",{},registry);retired=retired&&large.retired;check(large.exact&&large.definitions==1,"wide tags voxels and string capacities are source bounded exactly");report["wide"]=Receipt(large);
      observation::Counts metadata;bool known=false;{observation::Scope epoch(0);auto captured=ReadPrefabLibraryInputFamily(library);auto capturedDefinition=ReadPrefabDefinitionInputFamily(library->GetInputSourceSnapshot("item"));known=captured.Current().supported&&capturedDefinition.Current().supported;metadata=observation::Snapshot();}
      end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;check(known&&!metadata.attempts,"source capture and validation issue zero ordinary requests");report["metadata_requests"]=metadata.attempts;
      CatalogOwnerProfileBinding legacy;for(size_t i=0;i<static_cast<size_t>(CatalogOwnerRow::Count);++i)legacy.Cover(static_cast<CatalogOwnerRow>(i));for(size_t i=0;i<9;++i)legacy.Supply(static_cast<CatalogInputFamily>(i),source);legacy.runtime_history_known=true;
      CatalogSourcedInputProfiles five;five.Add(CatalogInputFamily::BlockMerge,ReadBlockMergeInputFamily(merge.root));five.Add(CatalogInputFamily::FeaturesRefs,ReadFeaturesRefsInputFamily(UObjectFeatureConfigStorage::GetInputSourceSnapshot(),UWorldGenRefs::GetInputSourceSnapshot()));five.Add(CatalogInputFamily::ManagedFiles,ReadManagedFilesInputFamily(document,CatalogJsonKind::Pack));five.Add(CatalogInputFamily::PackRegistry,ReadPackRegistryInputFamily(UWorldGenPack::GetInputSourceSnapshot()));five.Add(CatalogInputFamily::PrefabLibrary,ReadPrefabLibraryInputFamily(library));
      const auto bound=BindSourcedCatalogOwnerProfiles(BoundCatalogOwnerSource(catalog_composition_fixture::OwnerCountProfile()),legacy,five,source,0);
      check(five.CurrentFamilies()==47&&!bound.supported&&!bound.requested_heap_upper,"five actual input families still refuse missing four despite legacy maxima");report["binding"]={{"actual_mask",five.CurrentFamilies()},{"all",511},{"supported",bound.supported},{"upper",bound.requested_heap_upper}};
      uint64_t maxRevision=UINT64_MAX;NameStorageEnvelope revisionSource{0,true,false};AdvancePrefabSourceRevision(maxRevision,revisionSource);const auto overflow=ComposeBlockMergeInputPayload(SIZE_MAX,1,true,false);
      check(maxRevision==UINT64_MAX&&revisionSource.overflow&&!revisionSource.supported&&overflow.overflow&&!overflow.supported,"checked revision and source overflow refuse without large allocation");
      check(sizeof(ImmutableCatalogInputSource)==48&&sizeof(CatalogInputVersionSource)==136&&sizeof(CatalogSourcedInputProfiles)==1240&&sizeof(PrefabStoredDefinition)==64&&sizeof(PrefabRebindPending)==72,"definition layout stays unchanged and library node pending metadata are explicit");
      report["layout"]={{"definition",sizeof(WorldObjectDefinition)},{"voxel",sizeof(ObjectVoxel)},{"library",sizeof(UObjectLibrary)},{"stored_entry",sizeof(PrefabStoredDefinition)},{"pending",sizeof(PrefabRebindPending)},{"birth",sizeof(ImmutableCatalogInputSource)},{"version_source",sizeof(CatalogInputVersionSource)},{"source_frame",sizeof(CatalogSourcedInputProfiles)}};
      check(retired,"all isolated index definition diagnostic and weak tail epochs retire every request");merge.Retire();
    }
  }catch(const std::exception &error){report["exception"]=error.what();check(false,"fixture completed");}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_SCOPED_PREFAB_LIBRARY_INPUT_SOURCE";
  report["scope"]="Actual current library index and escaped immutable definition per-typed-input source. With accepted other4:mask47/511,5/9;A02,missing4,all18 owners/default admission/C05/C06/E12/full S0-S6 remain OPEN.";
  std::ofstream out(output,std::ios::binary);out<<report.dump(2)<<'\n';out.close();return !out||failures?1:0;
}
} // namespace cutum::prefab_library_input_source_fixture
