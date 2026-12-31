#pragma once
#include "Test/RuntimeTextSourceFixture.h"
#include <thread>
#include <future>
namespace cutum::runtime_text_typed_source_fixture
{
using Json=nlohmann::json;namespace rt=runtime_text_source_fixture;
template<class T>constexpr size_t Factory()
{
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  return sizeof(std::_Ref_count_obj2<T>);
#else
  return 0;
#endif
}
template<class T>RuntimeTextInputSourceSnapshot Snapshot(const T &root){return ReadRuntimeTextInputSource(root);}
inline RuntimeTextInputSourceSnapshot Snapshot(const UBlockRegistry &){return UBlockRegistry::GetCallingThreadNameInputSourceSnapshot();}
template<class T>CatalogInputVersionSource Read(const std::shared_ptr<T> &root)
{return ReadRuntimeTextInputFamily(std::shared_ptr<const T>(root));}
struct Variant {bool snapshot{},alias{},control{},independent{},wrong{},metadata{},noLease{};Json receipt;};
template<class Make>Variant Probe(uint64_t kind,Make make)
{
  auto root=make(),other=make();using T=typename decltype(root)::element_type;Variant out;
  const auto strong=root.use_count();const auto source=Read(root),separate=Read(other);const auto actual=Snapshot(*root);const auto current=source.Current();
  out.noLease=root.use_count()==strong;
  const auto target=kind==5?actual.identity:reinterpret_cast<uintptr_t>(root.get());
  out.snapshot=current.supported&&!current.overflow&&current.requested_heap_upper==actual.payload.requested&&!current.decoder_request_bytes&&source.ObjectIdentity()==reinterpret_cast<const void*>(target)&&source.Stamp().revision==kind;
  std::shared_ptr<const T> alias(root,root.get()),foreign(root.get(),[](const T*){});
  CatalogSourcedInputProfiles a,b,c,d;
  out.alias=a.Add(CatalogInputFamily::RuntimeText,source)==CatalogSourcedInputProfiles::Result::Added&&a.Add(CatalogInputFamily::RuntimeText,ReadRuntimeTextInputFamily(alias))==CatalogSourcedInputProfiles::Result::Alias&&a.CurrentFamilies()==256;
  b.Add(CatalogInputFamily::RuntimeText,source);out.control=b.Add(CatalogInputFamily::RuntimeText,ReadRuntimeTextInputFamily(foreign))==CatalogSourcedInputProfiles::Result::Rejected&&!b.CurrentFamilies();
  c.Add(CatalogInputFamily::RuntimeText,source);out.independent=c.Add(CatalogInputFamily::RuntimeText,separate)==CatalogSourcedInputProfiles::Result::Rejected&&!c.CurrentFamilies();
  auto x=source.Stamp(),y=x,z=x;++x.revision;++y.child_revision;z.child_identity^=1;
  out.wrong=!source.Current(x).supported&&!source.Current(y).supported&&!source.Current(z).supported&&d.Add(CatalogInputFamily::GpuPublication,source)==CatalogSourcedInputProfiles::Result::Rejected;
  const auto counts=BoundCatalogOwnerSource(catalog_composition_fixture::OwnerCountProfile());CatalogOwnerProfileBinding supplied;
  for(size_t i=0;i<18;++i)supplied.Cover(static_cast<CatalogOwnerRow>(i));supplied.runtime_history_known=true;
  {rt::CheckedScope epoch(0);const auto captured=Read(root);CatalogSourcedInputProfiles frame;
    const auto first=frame.Add(CatalogInputFamily::RuntimeText,captured),again=frame.Add(CatalogInputFamily::RuntimeText,ReadRuntimeTextInputFamily(alias));
    const auto bound=BindSourcedCatalogOwnerProfiles(counts,supplied,frame,captured.Current(),0);
    const auto overflow=BindSourcedCatalogOwnerProfiles(counts,supplied,frame,captured.Current(),SIZE_MAX,true,true);
    out.metadata=captured.Current().supported&&first==CatalogSourcedInputProfiles::Result::Added&&again==CatalogSourcedInputProfiles::Result::Alias&&!bound.supported&&!bound.requested_heap_upper&&overflow.overflow&&!overflow.supported&&!observation::Snapshot().attempts&&!observation::Snapshot().refusals;}
  out.receipt={{"kind",kind},{"snapshot",out.snapshot},{"alias",out.alias},{"control",out.control},{"independent",out.independent},{"wrong_family_kind_stamp",out.wrong},{"metadata_zero_requests",out.metadata},{"no_strong_lease",out.noLease},{"payload",current.requested_heap_upper},{"root_factory_separate",Factory<T>()}};return out;
}
template<class Make>Json Lifetime(uint64_t kind,Make make)
{
  // Warm constructor/destructor runtime initialization outside the observed
  // epoch. Other non-text root contents remain distinct from this family.
  {auto warm=make();}rt::ReleaseNames();
  using T=typename decltype(make())::element_type;std::shared_ptr<T> root;CatalogInputVersionSource source;observation::Counts counts;
  {rt::CheckedScope epoch;root=make();source=Read(root);counts=observation::Snapshot();}
  const auto payload=source.Current();const size_t factory=Factory<T>();const bool separate=payload.supported&&counts.live>=payload.requested_heap_upper+factory;
  const bool exactTextRoot=kind==3||kind==5||counts.live==payload.requested_heap_upper+factory;
  root.reset();const auto firstTail=observation::Snapshot().live;
  const auto expectedFirst=factory+(kind==5?payload.requested_heap_upper:0);
  const bool expired=!source.Current().supported;
  ReleaseCallingThreadCatalogReads();const auto weakTail=observation::Snapshot().live;
  source={};const bool zero=!observation::Snapshot().live&&!observation::Snapshot().blocks;
  std::shared_ptr<const T> null;const bool nullUnknown=!ReadRuntimeTextInputFamily(null).Current().supported;
  return {{"kind",kind},{"pass",separate&&exactTextRoot&&expired&&nullUnknown&&firstTail==expectedFirst&&weakTail==factory&&zero},
    {"source",payload.requested_heap_upper},{"ordinary",counts.live},{"root_factory_separate",factory},{"additional_non_text_root_contents",counts.live>=factory+payload.requested_heap_upper?counts.live-factory-payload.requested_heap_upper:0},
    {"first_tail",firstTail},{"expected_first_tail",expectedFirst},{"weak_factory_tail",weakTail},{"null_expired",expired&&nullUnknown},{"zero",zero}};
}
inline int Run(const char *reportPath)
{
  const std::filesystem::path output(reportPath);if(std::filesystem::exists(output))return 2;
  Json report={{"schema","runtime-text-typed-source-rt2.v1"},{"cases",Json::array()},{"boundary_checks",Json::array()},{"variants",Json::array()}};size_t failures=0;
  const auto check=[&](const char *id,bool pass){report["cases"].push_back({{"id",id},{"pass",pass}});if(!pass)++failures;};
  try{
    auto request=std::make_shared<ChunkPopulateRequest>();rt::Author(request->settings);std::shared_ptr<const ProceduralSettings> settings(request,&request->settings);
    const auto fixed=ReadRuntimeTextInputSource(*settings);const auto typed=ReadRuntimeTextInputFamily(settings);
    const bool values=rt::Values(*settings),actual=rt::Exact(fixed,*settings),known=typed.Current().supported&&typed.Current().requested_heap_upper==fixed.payload.requested;
    for(const auto &[label,pass]:std::array<std::pair<const char*,bool>,3>{{{"actual_request_settings_values",values},{"RT1_fixed_source",actual},{"typed_source",known}}})report["boundary_checks"].push_back({{"check",label},{"pass",pass}});
    if(!values||!actual||!known){report["status"]="FAIL_BOUNDARY";report["failures"]=1;report["remaining"]="NOT_RUN_EXPECTED_CONTROL_BOUNDARY";std::ofstream stream(output);stream<<report.dump(2)<<'\n';return stream?1:2;}
    auto definitions=MakePipelineStorageDefinitions();auto registry=std::make_shared<UBlockRegistry>(nullptr,definitions);UBlockWorld blockWorld;const std::string label(137,'o');
    const auto makeSettings=[] {auto p=std::make_shared<ProceduralSettings>();rt::Author(*p);return p;};
    const auto makeContext=[&] {auto p=std::make_shared<WorldGenContext>(blockWorld,*registry,*settings);p->WorldgenOwnerPackId=label;return p;};
    const auto makeWorld=[&] {auto p=std::make_shared<UWorld>(nullptr,nullptr);p->SetProceduralSettings(*settings,false);p->SetResourcePackSelection({}, {},label);return p;};
    const auto makePopulator=[&] {return std::make_shared<UPipelineChunkPopulator>(*registry,nullptr,label);};
    const auto folder=output.parent_path()/(output.stem().string()+"-owned-files");if(!std::filesystem::create_directory(folder))throw std::runtime_error("fresh RuntimeText typed files");
    auto merge=catalog_input_family_source_fixture::Prepare(folder/"merge");const auto row=merge.root->GetCubeDescriptors().at(0);
    const auto makeRegistry=[&] {auto p=std::make_shared<UBlockRegistry>(nullptr,definitions);p->SetMergeRegistry(merge.root);if(p->GetTypeNameById(row.Id)!=row.Name)throw std::runtime_error("actual merge name");return p;};
    const std::array<Variant,5> variants{Probe(1,makeSettings),Probe(2,makeContext),Probe(3,makeWorld),Probe(4,makePopulator),Probe(5,makeRegistry)};
    const auto all=[&](auto field){return std::all_of(variants.begin(),variants.end(),[&](const auto &v){return v.*field;});};for(const auto &v:variants)report["variants"].push_back(v.receipt);
    check("R13",all(&Variant::snapshot)&&all(&Variant::noLease));
    report["field_changes"]=Json::array();bool fields=true;
    const auto change=[&](const char *owner,int field,auto root,auto operation){const auto before=Read(root);CatalogSourcedInputProfiles frame;frame.Add(CatalogInputFamily::RuntimeText,before);operation(*root);const auto after=Read(root);
      const bool pass=!before.Current().supported&&!frame.CurrentFamilies()&&after.Current().supported;fields=fields&&pass;report["field_changes"].push_back({{"owner",owner},{"field",field},{"pass",pass}});};
    for(int field=0;field<3;++field)change("settings",field,makeSettings(),[&](auto &v){auto *text=field==0?&v.SeedText:field==1?&v.WorldGenPackId:&v.WorldGenPresetId;text->append(17000,'x');});
    for(int field=0;field<4;++field)change("context",field,makeContext(),[&](auto &v){auto *text=field==0?&v.Settings.SeedText:field==1?&v.Settings.WorldGenPackId:field==2?&v.Settings.WorldGenPresetId:&v.WorldgenOwnerPackId;text->append(17000,'x');});
    for(int field=0;field<4;++field)change("world",field,makeWorld(),[&](auto &v){if(field==3)v.SetResourcePackSelection({}, {},std::string(17000,'x'));else{auto next=v.GetProceduralSettings();auto *text=field==0?&next.SeedText:field==1?&next.WorldGenPackId:&next.WorldGenPresetId;text->append(17000,'x');v.SetProceduralSettings(next,false);}});
    report["compensated_changes"]=Json::array();bool compensated=true;
    const auto swap=[&](auto root,auto operation){const auto before=Read(root);const auto sum=before.Current().requested_heap_upper;operation(*root);const auto after=Read(root);const bool pass=!before.Current().supported&&after.Current().supported&&after.Current().requested_heap_upper==sum;compensated=compensated&&pass;report["compensated_changes"].push_back({{"pass",pass},{"unchanged_total",sum}});};
    swap(makeSettings(),[](auto &v){v.SeedText.swap(v.WorldGenPackId);});swap(makeSettings(),[](auto &v){v.WorldGenPackId.swap(v.WorldGenPresetId);});swap(makeContext(),[](auto &v){v.Settings.WorldGenPresetId.swap(v.WorldgenOwnerPackId);});check("R14",fields&&compensated);
    auto neutral=makeSettings();const auto neutralSource=Read(neutral);std::fill(neutral->SeedText.begin(),neutral->SeedText.end(),'n');++neutral->SeaLevel;
    auto neutralContext=makeContext();const auto contextSource=Read(neutralContext);std::fill(neutralContext->WorldgenOwnerPackId.begin(),neutralContext->WorldgenOwnerPackId.end(),'n');++neutralContext->Settings.SeaLevel;
    auto neutralWorld=makeWorld();const auto worldSource=Read(neutralWorld);auto neutralSettings=neutralWorld->GetProceduralSettings();std::fill(neutralSettings.SeedText.begin(),neutralSettings.SeedText.end(),'n');++neutralSettings.SeaLevel;neutralWorld->SetProceduralSettings(neutralSettings,false);neutralWorld->SetResourcePackSelection({}, {},std::string(label.size(),'n'));
    auto immutable=makePopulator();const auto immutableSource=Read(immutable);check("R15",neutralSource.Current().supported&&contextSource.Current().supported&&worldSource.Current().supported&&immutableSource.Current().supported&&neutral->SeedText[0]=='n'&&neutralWorld->GetProceduralSettings().SeedText[0]=='n');
    check("R16",all(&Variant::alias)&&all(&Variant::control)&&all(&Variant::independent)&&all(&Variant::wrong));
    rt::ReleaseNames();report["lifetimes"]=Json::array();bool lifetimes=true;
    const auto lifetime=[&](auto value){lifetimes=lifetimes&&value["pass"].template get<bool>();report["lifetimes"].push_back(std::move(value));};
    lifetime(Lifetime(1,makeSettings));lifetime(Lifetime(2,makeContext));lifetime(Lifetime(3,makeWorld));lifetime(Lifetime(4,makePopulator));lifetime(Lifetime(5,makeRegistry));
    auto containing=makeWorld();std::shared_ptr<const ProceduralSettings> inlineSettings(containing,&containing->GetProceduralSettings());auto inlineSource=ReadRuntimeTextInputFamily(inlineSettings);const bool inlineKnown=inlineSource.Current().supported;inlineSettings.reset();containing.reset();check("R17",lifetimes&&inlineKnown&&!inlineSource.Current().supported);

    auto names=makeRegistry();auto nameSource=Read(names);const auto beforeName=UBlockRegistry::GetCallingThreadNameInputSourceSnapshot();std::shared_ptr<const UBlockRegistry> nameAlias(names,names.get());CatalogSourcedInputProfiles nameFrame;
    const bool nameAliasOk=nameFrame.Add(CatalogInputFamily::RuntimeText,nameSource)==CatalogSourcedInputProfiles::Result::Added&&nameFrame.Add(CatalogInputFamily::RuntimeText,ReadRuntimeTextInputFamily(nameAlias))==CatalogSourcedInputProfiles::Result::Alias;
    const auto *same=&names->GetTypeNameById(row.Id);const bool unchanged=nameSource.Current().supported&&reinterpret_cast<uintptr_t>(same)==beforeName.identity;
    rt::ReleaseNames();const bool retiredNames=!nameSource.Current().supported&&!nameFrame.CurrentFamilies();auto emptySource=Read(names);const bool emptyKnown=emptySource.Current().supported&&!emptySource.Current().requested_heap_upper;
    names->GetTypeNameById(row.Id);check("R18",nameAliasOk&&unchanged&&retiredNames&&emptyKnown&&!emptySource.Current().supported&&Read(names).Current().supported);
    auto parentSource=Read(names);bool foreignRejected=false,foreignZero=false;
    {
      const auto initial=CatalogNameBuffer::Read();
      std::promise<void> release;
      auto ready=release.get_future().share();
      std::array<std::promise<RuntimeTextInputSourceSnapshot>,2> published;
      const auto work=[&](size_t i){
        names->GetTypeNameById(row.Id);
        published[i].set_value(UBlockRegistry::GetCallingThreadNameInputSourceSnapshot());
        ready.wait();
        if (!i) rt::ReleaseNames(); // Other worker retires through TLS destruction.
      };
      std::thread a(work,0),b(work,1);
      auto one=published[0].get_future().get(),two=published[1].get_future().get();
      const auto overlap=CatalogNameBuffer::Read();
      const bool stable=overlap.Current() && !initial.Current();
      release.set_value();a.join();b.join();
      const auto end=CatalogNameBuffer::Read();
      if (!stable || !end.Current() || overlap.Current() || initial.bytes!=end.bytes ||
          initial.owners!=end.owners || !one.payload.supported || !two.payload.supported ||
          !one.requests[0] || !one.requests[3] || one.requests!=two.requests ||
          overlap.bytes[0]!=initial.bytes[0]+2*one.requests[3] ||
          overlap.bytes[1]!=initial.bytes[1]+2*one.requests[0] ||
          overlap.owners[0]!=initial.owners[0]+2 || overlap.owners[1]!=initial.owners[1]+2)
        throw std::runtime_error("worker name storage and retirement");
      report["name_storage"]={{"initial",initial.bytes},{"overlap",overlap.bytes},{"end",end.bytes},
          {"per_worker",one.payload.requested},{"stale_rejected",true},{"retired",true}};
    }
    std::thread foreign([&]{rt::CheckedScope epoch(0);foreignRejected=!parentSource.Current().supported;foreignZero=!observation::Snapshot().attempts&&!observation::Snapshot().refusals;});foreign.join();
    CatalogInputVersionSource workerSource;uint64_t firstIncarnation{},secondIncarnation{};bool workerCurrent=false,reentryRejected=false;
    std::thread first([&]{names->GetTypeNameById(row.Id);workerSource=Read(names);firstIncarnation=workerSource.Stamp().child_revision;workerCurrent=workerSource.Current().supported;});first.join();
    const bool workerExpiredHere=!workerSource.Current().supported;
    std::thread second([&]{names->GetTypeNameById(row.Id);secondIncarnation=UBlockRegistry::GetCallingThreadNameInputSourceSnapshot().incarnation;reentryRejected=!workerSource.Current().supported;});second.join();
    std::atomic<uint64_t> exhausted{UINT64_MAX};check("R19",foreignRejected&&foreignZero&&workerCurrent&&workerExpiredHere&&reentryRejected&&firstIncarnation&&secondIncarnation>firstIncarnation&&IssueRuntimeTextThreadIncarnation(exhausted)==0);
    report["threads"]={{"foreign_rejected",foreignRejected},{"foreign_zero_requests",foreignZero},{"original_worker_current",workerCurrent},{"retired_worker_rejected",workerExpiredHere},{"reentry_rejected",reentryRejected},{"first_incarnation",firstIncarnation},{"second_incarnation",secondIncarnation}};
    auto raw=std::make_shared<std::string>("unrelated");std::shared_ptr<const std::string> rawAlias(request,&request->settings.SeedText);auto sets=std::make_shared<WorldGenSets>();auto supplied=std::make_shared<RuntimeTextInputSourceSnapshot>(ComposeRuntimeTextInputRequests({1,2,3,4},true));
    check("R20",!ReadRuntimeTextInputFamily(std::shared_ptr<const std::string>(raw)).Current().supported&&!ReadRuntimeTextInputFamily(rawAlias).Current().supported&&!ReadRuntimeTextInputFamily(std::shared_ptr<const WorldGenSets>(sets)).Current().supported&&!ReadRuntimeTextInputFamily(std::shared_ptr<const RuntimeTextInputSourceSnapshot>(supplied)).Current().supported&&!std::is_constructible_v<CatalogInputVersionSource,RuntimeTextInputSourceSnapshot>);
    check("R21",all(&Variant::metadata));const auto layout=GetRuntimeCoreInlineLayout();
    check("R22",sizeof(CatalogInputVersionSource)==136&&sizeof(CatalogSourcedInputProfiles)==1240&&RuntimeInlineLayout::Count==24&&layout.present==RuntimeInlineLayout::All&&layout.widths[static_cast<size_t>(RuntimeInlineCell::RegistryNameClock)]==8&&layout.widths[static_cast<size_t>(RuntimeInlineCell::RegistryNameKey)]==8);
    report["layout"]={{"profile",sizeof(CatalogInputVersionSource)},{"frame",sizeof(CatalogSourcedInputProfiles)},{"inline_cells",RuntimeInlineLayout::Count},{"clock",8},{"TLS_key",8}};
    auto joined=makeWorld();auto runtime=Read(joined);std::shared_ptr<const WorldGenInputState> worldInputs(joined,&joined->GetWorldGenInputState());const auto worldInputSource=ReadWorldInputsInputFamily(worldInputs);
    CatalogSourcedInputProfiles overlap;const bool firstAdd=overlap.Add(CatalogInputFamily::RuntimeText,runtime)==CatalogSourcedInputProfiles::Result::Added;
    const bool conflict=overlap.Add(CatalogInputFamily::WorldInputs,worldInputSource)==CatalogSourcedInputProfiles::Result::Rejected&&!overlap.CurrentFamilies();
    check("R25",runtime.Current().supported&&worldInputSource.Current().supported&&firstAdd&&conflict);report["containing_control_overlap"]={{"runtime_supported",runtime.Current().supported},{"world_inputs_supported",worldInputSource.Current().supported},{"rejected",conflict}};
    ReleaseCallingThreadCatalogReads();merge.Retire();
  }catch(const std::exception &error){++failures;report["exception"]=error.what();}
  report["status"]=failures?"FAIL":"PASS_SCOPED_RT2_TYPED_RUNTIME_TEXT";report["failures"]=failures;report["family_qualified"]=false;report["external_required"]={"R23_R24_R25_actual_nine","RT3_R26_R30"};
  std::ofstream stream(output);stream<<report.dump(2)<<'\n';return !stream?2:failures?1:0;
}
}
