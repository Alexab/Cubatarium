#pragma once
#include "Test/WorldInputsSourceFixture.h"
#include "WorldGen/Core/IUChunkPopulator.h"
#include "Diagnostics/MemoryAccounting/CatalogThreadReads.h"
#include "Test/CatalogInputHistoryFixture.h"
#include "Test/WorldGenPublicationFixture.h"
namespace cutum::runtime_text_nine_families_fixture
{
inline nlohmann::json CheckManagedLifetime(const std::filesystem::path &folder)
{
  using Owner=ManagedCatalogDocument;
  const auto require=[](bool pass,const char *label){if (!pass) throw std::runtime_error(label);};
  const auto initial=Owner::ReadLive();
  auto make=[&] {
    std::istringstream input(R"({"model":{"parts":[1,2,3,4,5],"label":"a long immutable part name"}})");
    return Owner::ReadStream(input,folder/"visual-model.json",CatalogJsonKind::Definitions);
  };
  auto first=make(),second=make();
  auto weak=std::weak_ptr<const Owner>(first);
  std::function<bool()> callback=[first,second]{return first->Data()==second->Data();};
  auto alias=callback;
  const auto payload=first->Payload().requested+second->Payload().requested;
  first.reset();second.reset();
  const auto held=Owner::ReadLive();
  require(initial.Known() && !initial.Current() && held.Current() && callback() && alias() &&
          held.owners==initial.owners+2 && held.payload==initial.payload+payload && payload,"two callback documents");
  callback={};
  require(held.Current() && !weak.expired(),"alias does not release");
  alias={};
  const auto end=Owner::ReadLive();
  require(!held.Current() && weak.expired() && end.Current() && end.owners==initial.owners &&
          end.payload==initial.payload,"last callback releases documents");
  const auto before=CatalogBuildLifetime::Read();
  bool failed=false;
  try
  {
    std::istringstream broken("{");
    (void)Owner::ReadStream(broken,folder/"failed.json",CatalogJsonKind::Pack);
  }
  catch (const nlohmann::json::exception &) {failed=true;}
  require(failed && end.Current() && !before.Current() && CatalogBuildLifetime::Read().Idle(),"failed parse unwind");
  return {{"owners",held.owners-initial.owners},{"payload",payload},{"retired",true},{"parse_failure",failed}};
}
inline bool Qualified(const CatalogCandidateEnvelope &value){return value.supported&&!value.overflow;}
inline int Run(const char *reportPath)
{
  using Json=nlohmann::json;namespace fs=std::filesystem;
  const fs::path output(reportPath);if(fs::exists(output))return 2;Json report={{"schema","runtime-text-nine-families.v1"},{"cases",Json::array()}};size_t failures=0;
  const auto check=[&](const char *id,bool pass){report["cases"].push_back({{"id",id},{"pass",pass}});if(!pass)++failures;};
  try{
    namespace prior=catalog_input_family_source_fixture;namespace pf=prefab_composition_fixture;namespace pack=pack_registry_input_source_fixture;
    const auto folder=output.parent_path()/(output.stem().string()+"-owned-files");if(!fs::create_directory(folder))throw std::runtime_error("fresh typed9 files");
    const auto beforeResources=CatalogBuildLifetime::Read();
    report["managed_lifetime"]=CheckManagedLifetime(folder);
    UBlockingWorkPump::Clear();auto merge=prior::Prepare(folder/"merge");pack::MakeInput(folder/"pack",true);
    if(!UWorldGenPack::LoadFromDirectory((folder/"pack").string()))throw std::runtime_error("actual typed9 pack");
    VisualLoaderSource visual(VisualLoaderKind::Rigid);auto document=visual.ReadManagedDocument(folder/"pack/pack.json",CatalogJsonKind::Pack);
    auto definitions=std::make_shared<UBlockDefinitionStorage>();pf::Define(*definitions,101);UBlockRegistry registry(nullptr,definitions);
    pf::Write(folder/"prefab/item.json",pf::RichObject(0));auto library=std::make_shared<UObjectLibrary>();library->LoadMerged(folder/"prefab",{},registry);
    const auto afterResources=CatalogBuildLifetime::Read();
    if(!afterResources.Idle() || beforeResources.Current() ||
       afterResources.started[4]<=beforeResources.started[4] || afterResources.started[5]<=beforeResources.started[5])
      throw std::runtime_error("real merge and prefab construction intervals");
    report["resource_intervals"]=true;
    auto world=std::make_shared<WorldGenInputState>();std::string error;if(!world->ParseSettings(world_inputs_source_fixture::TypedInput("typed9"),error))throw std::runtime_error("actual typed9 world settings");
    auto cpu=std::make_shared<UTextureBaseStorage>();cpu->Register(std::string(69,'c'),std::string(91,'p'));
    auto base=std::make_shared<UTextureBaseStorage>();base->Register(std::string(71,'g'),std::string(93,'p'));
    auto gpu=std::make_shared<UTextureCubeStorage>(base);gpu->SetBlockDefinitions(definitions);
    {
      using Lifetime=CatalogBuildLifetime;
      using Kind=Lifetime::Kind;
      using Candidate=Lifetime::Candidate;
      const auto real=Lifetime::Read();
      const auto count=[&](Candidate c) {
        const auto i=static_cast<size_t>(c);
        return real.candidates[i]-beforeResources.candidates[i];
      };
      if (!real.Idle() || real.conflicts!=beforeResources.conflicts ||
          count(Candidate::Definitions)<1 || !count(Candidate::Replacement) ||
          !count(Candidate::PrefabFile) || count(Candidate::CpuRow)<2 || afterResources.Current())
        throw std::runtime_error("real catalog candidate ingress");
      const auto trial=[](unsigned mode) {
        const auto start=Lifetime::Read();
        try {
          Lifetime apply(Kind::Apply),textures(Kind::Textures),storage(Candidate::CpuStorage);
          if (mode==1) {
            std::thread other([]{ Lifetime row(Candidate::CpuRow); });
            other.join();
          }
          Lifetime row(Candidate::CpuRow);
          const auto held=Lifetime::Read();
          if (held.depth!=Lifetime::MaxDepth || held.Idle() || start.Current())
            throw std::runtime_error("live candidate boundary");
          if (mode==2) {Lifetime nested(Candidate::CpuRow);}
          if (mode==3) throw 3;
        } catch (int code) {if (code!=3) throw;}
        const auto end=Lifetime::Read();
        if (!end.Current() || end.applyExit!=end.candidateRevision ||
            end.SameInterval(start)!=(mode==0 || mode==3))
          throw std::runtime_error("constructor overlap, unwind or retry");
      };
      trial(0);trial(1);trial(2);trial(3);trial(0);
      const auto stale=Lifetime::Read();
      { Lifetime other(Candidate::CubeLoad); }
      { Lifetime apply(Kind::Apply); }
      if (Lifetime::Read().SameInterval(stale)) throw std::runtime_error("stale independent constructor");
      report["candidate_ingress"]={{"definitions",count(Candidate::Definitions)},
        {"replace",count(Candidate::Replacement)},{"files",count(Candidate::PrefabFile)},
        {"cpu_rows",count(Candidate::CpuRow)},{"depth",Lifetime::MaxDepth},
        {"overlap_rejected",true},{"stale_rejected",true},{"retry_idle",Lifetime::Read().Idle()}};
    }
    auto request=std::make_shared<ChunkPopulateRequest>();request->settings.SeedText.assign(8193,'s');request->settings.WorldGenPackId.assign(61,'p');request->settings.WorldGenPresetId.assign(4097,'r');
    std::shared_ptr<const ProceduralSettings> requestSettings(request,&request->settings);
    const std::array<CatalogInputVersionSource,9> sources{
      ReadPackRegistryInputFamily(UWorldGenPack::GetInputSourceSnapshot()),
      ReadFeaturesRefsInputFamily(UObjectFeatureConfigStorage::GetInputSourceSnapshot(),UWorldGenRefs::GetInputSourceSnapshot()),
      ReadBlockMergeInputFamily(merge.root),ReadPrefabLibraryInputFamily(library),ReadWorldInputsInputFamily(world),
      ReadManagedFilesInputFamily(document,CatalogJsonKind::Pack),ReadCpuTextureInputFamily(cpu),ReadGpuPublicationInputFamily(gpu),ReadRuntimeTextInputFamily(requestSettings)};
    const auto frame=[&](size_t missing=9){CatalogSourcedInputProfiles out;for(size_t i=0;i<9;++i)if(i!=missing)out.Add(static_cast<CatalogInputFamily>(i),sources[i]);return out;};
    NameStorageEnvelope selected{0,true,false};for(const auto &source:sources){const auto current=source.Current();selected.supported=selected.supported&&current.supported;selected.overflow=selected.overflow||current.overflow;NameStorageAdd(selected,current.requested_heap_upper);}
    const RetainedCatalogEnvelope selectedPayloads{selected.requested,0,selected.supported&&!selected.overflow,selected.overflow};
    const auto domain=catalog_composition_fixture::OwnerCountProfile();const auto counts=BoundCatalogOwnerSource(domain);const auto copies=BoundCatalogRuntimeTextCopies(domain);
    CatalogOwnerProfileBinding supplied;for(size_t i=0;i<18;++i)supplied.Cover(static_cast<CatalogOwnerRow>(i));
    supplied.runtime_history_known=true;supplied.runtime_text_copies=copies.copies;supplied.registry_name_threads=copies.name_threads;
    const auto nine=frame();const auto bound=BindSourcedCatalogOwnerProfiles(counts,supplied,nine,selectedPayloads,0);
    const bool realRequest=sources[8].ObjectIdentity()==&request->settings&&sources[8].Current().requested_heap_upper==ReadRuntimeTextInputSource(request->settings).payload.requested;
    check("R23",nine.CurrentFamilies()==511&&selectedPayloads.supported&&Qualified(bound)&&realRequest&&copies.copies>0&&copies.name_threads>0);
    report["selected_binding"]={{"actual_mask",nine.CurrentFamilies()},{"all",511},{"qualified",Qualified(bound)},{"upper",bound.requested_heap_upper},{"selected_payload_sum",selectedPayloads.requested_heap_upper},
      {"runtime_copies_supplied",copies.copies},{"name_threads_supplied",copies.name_threads},{"real_request_inline_owner",realRequest},
      {"scope","Actual nine per-selected-input payloads and existing explicit supplied count/history example only. Root/control allocations and actual18-owner/default domain admission remain A03/A04/E12;no whole engine or process qualification."}};
    bool missingFamilies=true;report["missing_families"]=Json::array();
    for(size_t i=0;i<9;++i){const auto subset=frame(i);const auto rejected=BindSourcedCatalogOwnerProfiles(counts,supplied,subset,selectedPayloads,0);const bool pass=!Qualified(rejected)&&!rejected.requested_heap_upper&&subset.CurrentFamilies()==(511^(uint64_t{1}<<i));missingFamilies=missingFamilies&&pass;report["missing_families"].push_back({{"family",i},{"pass",pass}});}
    bool missingRows=true;report["missing_rows"]=Json::array();
    for(size_t i=0;i<18;++i){auto rows=supplied;rows.covered_rows&=~(uint64_t{1}<<i);const auto rejected=BindSourcedCatalogOwnerProfiles(counts,rows,nine,selectedPayloads,0);const bool pass=!Qualified(rejected);missingRows=missingRows&&pass;report["missing_rows"].push_back({{"row",i},{"pass",pass}});}
    auto noHistory=supplied;noHistory.runtime_history_known=false;auto unknownCount=counts;unknownCount.supported=false;
    auto unknownActual=selectedPayloads;unknownActual.supported=false;
    const bool history=!Qualified(BindSourcedCatalogOwnerProfiles(counts,noHistory,nine,selectedPayloads,0));
    const bool unknown=!Qualified(BindSourcedCatalogOwnerProfiles(unknownCount,supplied,nine,selectedPayloads,0))&&!Qualified(BindSourcedCatalogOwnerProfiles(counts,supplied,nine,unknownActual,0))&&!Qualified(BindSourcedCatalogOwnerProfiles(counts,supplied,nine,selectedPayloads,0,false));
    const auto overflow=BindSourcedCatalogOwnerProfiles(counts,supplied,nine,selectedPayloads,SIZE_MAX,true,true);const bool overflowRefused=!Qualified(overflow)&&overflow.overflow;
    const auto old=sources[8];request->settings.SeedText.append(17000,'x');const auto stale=BindSourcedCatalogOwnerProfiles(counts,supplied,nine,selectedPayloads,0);
    const bool invalidated=!old.Current().supported&&!Qualified(stale)&&!stale.requested_heap_upper;
    check("R24",missingFamilies&&missingRows&&history&&unknown&&overflowRefused&&invalidated);
    report["negative_binding"]={{"missing_each9",missingFamilies},{"missing_each18",missingRows},{"unknown_history",history},{"unknown_source",unknown},{"overflow_refused",overflowRefused},{"stale_rejected",invalidated}};
    CatalogSourcedInputProfiles overlap;overlap.Add(CatalogInputFamily::CpuTexture,ReadCpuTextureInputFamily(base));
    const bool sharedRejected=overlap.Add(CatalogInputFamily::GpuPublication,sources[7])==CatalogSourcedInputProfiles::Result::Rejected&&!overlap.CurrentFamilies();
    check("R25",sharedRejected);report["shared_base_overlap_rejected"]=sharedRejected;
    auto active=sources;
    active[8]=ReadRuntimeTextInputFamily(requestSettings);
    report["live_history"]=CheckInputHistory(active,folder/"replacement",base);
    report["worldgen_history"]=CheckWorldGenPublications(folder,active);
    ReleaseCallingThreadCatalogReads();merge.Retire();
  }catch(const std::exception &error){++failures;report["exception"]=error.what();}
  report["status"]=failures?"FAIL":"PASS_SCOPED_RT2_NINE_SELECTED_INPUTS";report["failures"]=failures;report["family_qualified"]=false;report["whole_domain_qualified"]=false;
  std::ofstream stream(output);stream<<report.dump(2)<<'\n';return !stream?2:failures?1:0;
}
}
