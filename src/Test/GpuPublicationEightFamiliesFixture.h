#pragma once
#include "Test/WorldInputsSourceFixture.h"
namespace cutum::gpu_publication_eight_families_fixture
{
inline int Run(const char *reportPath)
{
  using Json=nlohmann::json;namespace fs=std::filesystem;
  const fs::path output(reportPath);if(fs::exists(output))return 2;
  Json report={{"schema","gpu-publication-eight-families.v1"},{"cases",Json::array()}};size_t failures=0;
  try{
    namespace prior=catalog_input_family_source_fixture;namespace pf=prefab_composition_fixture;namespace pack=pack_registry_input_source_fixture;
    const auto folder=output.parent_path()/(output.stem().string()+"-owned-files");if(!fs::create_directory(folder))throw std::runtime_error("fresh typed8 files");
    UBlockingWorkPump::Clear();auto merge=prior::Prepare(folder/"merge");pack::MakeInput(folder/"pack",true);
    if(!UWorldGenPack::LoadFromDirectory((folder/"pack").string()))throw std::runtime_error("actual typed8 pack");
    VisualLoaderSource visual(VisualLoaderKind::Rigid);auto document=visual.ReadManagedDocument(folder/"pack/pack.json",CatalogJsonKind::Pack);
    auto definitions=std::make_shared<UBlockDefinitionStorage>();pf::Define(*definitions,101);UBlockRegistry registry(nullptr,definitions);
    pf::Write(folder/"prefab/item.json",pf::RichObject(0));auto library=std::make_shared<UObjectLibrary>();library->LoadMerged(folder/"prefab",{},registry);
    auto world=std::make_shared<WorldGenInputState>();std::string error;
    if(!world->ParseSettings(world_inputs_source_fixture::TypedInput("typed8"),error))throw std::runtime_error("actual typed8 settings");
    auto cpu=std::make_shared<UTextureBaseStorage>();cpu->Register(std::string(69,'c'),std::string(91,'p'));
    auto base=std::make_shared<UTextureBaseStorage>();base->Register(std::string(71,'g'),std::string(93,'p'));
    auto gpu=std::make_shared<UTextureCubeStorage>(base);gpu->SetBlockDefinitions(definitions);
    const auto gpuSource=ReadGpuPublicationInputFamily(gpu);CatalogSourcedInputProfiles eight;
    eight.Add(CatalogInputFamily::PackRegistry,ReadPackRegistryInputFamily(UWorldGenPack::GetInputSourceSnapshot()));
    eight.Add(CatalogInputFamily::FeaturesRefs,ReadFeaturesRefsInputFamily(UObjectFeatureConfigStorage::GetInputSourceSnapshot(),UWorldGenRefs::GetInputSourceSnapshot()));
    eight.Add(CatalogInputFamily::BlockMerge,ReadBlockMergeInputFamily(merge.root));
    eight.Add(CatalogInputFamily::PrefabLibrary,ReadPrefabLibraryInputFamily(library));
    eight.Add(CatalogInputFamily::WorldInputs,ReadWorldInputsInputFamily(world));
    eight.Add(CatalogInputFamily::ManagedFiles,ReadManagedFilesInputFamily(document,CatalogJsonKind::Pack));
    eight.Add(CatalogInputFamily::CpuTexture,ReadCpuTextureInputFamily(cpu));eight.Add(CatalogInputFamily::GpuPublication,gpuSource);
    CatalogSourcedInputProfiles overlap;overlap.Add(CatalogInputFamily::CpuTexture,ReadCpuTextureInputFamily(base));
    const bool sharedRejected=overlap.Add(CatalogInputFamily::GpuPublication,gpuSource)==CatalogSourcedInputProfiles::Result::Rejected&&!overlap.CurrentFamilies();
    CatalogOwnerProfileBinding supplied;for(size_t i=0;i<18;++i)supplied.Cover(static_cast<CatalogOwnerRow>(i));
    for(size_t i=0;i<9;++i)supplied.Supply(static_cast<CatalogInputFamily>(i),gpuSource.Current());supplied.runtime_history_known=true;
    const auto counts=BoundCatalogOwnerSource(catalog_composition_fixture::OwnerCountProfile());
    const auto legacy=BindCatalogOwnerProfiles(counts,supplied,gpuSource.Current(),0);
    const auto actual=BindSourcedCatalogOwnerProfiles(counts,supplied,eight,gpuSource.Current(),0);
    const bool pass=eight.CurrentFamilies()==255&&legacy.supported&&!actual.supported&&!actual.requested_heap_upper&&sharedRejected;
    report["cases"].push_back({{"id","G30"},{"pass",pass}});if(!pass)++failures;
    report["binding"]={{"actual_mask",eight.CurrentFamilies()},{"all",511},{"legacy_supported",legacy.supported},{"supported",actual.supported},
      {"upper",actual.requested_heap_upper},{"shared_base_rejected",sharedRejected},{"gpu_source",gpuSource.Current().supported}};merge.Retire();
  }catch(const std::exception &error){++failures;report["exception"]=error.what();}
  report["status"]=failures?"FAIL":"PASS_SCOPED_GP2_G30";report["failures"]=failures;report["family_qualified"]=false;
  std::ofstream stream(output);stream<<report.dump(2)<<'\n';return !stream?2:failures?1:0;
}
}
