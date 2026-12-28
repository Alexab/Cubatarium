#pragma once
#include "World/Core/WorldCooperativeOps.h"
#include "Core/Progress/IUProgressSink.h"
#include "Diagnostics/MemoryAccounting/SourceInputStorageCensus.h"
#include "Diagnostics/MemoryAccounting/CatalogInputFamilySource.h"
#include <fstream>

namespace cutum
{
struct WorldInputsWorldBindingProbe
{
  static void Load(UWorld &world,const std::string &path){world.LoadWorldData(path);}
  static void Save(UWorld &world,const std::string &path){world.SaveWorldData(path);}
};
namespace world_inputs_world_binding_fixture
{
inline int Run(const char *reportPath,nlohmann::json *captured=nullptr)
{
  using Json=nlohmann::json;const std::filesystem::path output(reportPath);
  if(std::filesystem::exists(output))return 2;Json report={{"schema","world-inputs-world-binding.v1"},{"cases",Json::array()}};
  const auto require=[&](bool good,const char *label){report["cases"].push_back({{"case",label},{"pass",good}});if(!good)throw std::runtime_error(label);};
  try{
    const auto root=output.parent_path()/(output.stem().string()+"-owned-world");require(std::filesystem::create_directory(root),"fresh_owned_world_folder");
    auto content=WorldOwnedFixtureContent(0);Json featureData;
    for(const char *name:{"vegetation","ground_cover","decoration","structures"})
      featureData[name]=Json::array({{{"object",std::string(129,'w')},{"biomes",Json::array({"plains"})}}});
    const auto featureFile=root/"features.json";{std::ofstream stream(featureFile);stream<<featureData.dump();}
    if(!UObjectFeatureConfigStorage::LoadFromFile(featureFile))throw std::runtime_error("actual world feature initialization");
    const auto features=UObjectFeatureConfigStorage::GetSnapshot();content.Features=features;UWorldGenContentPinScope pin(content);
    auto definitions=MakePipelineStorageDefinitions();UWorld world(nullptr,nullptr);WorldOwnedStorageProbe::Prepare(world,definitions,WorldOwnedFixtureSettings(0));world.SetWorldFolderPath(root.string());
    UWorldCooperativeSession create;UNullProgressSink sink;create.BeginCreate(world,"WorldInputs source fixture",false);create.Tick(world,sink,1);create.CancelBackgroundWorkers();create.Cancel();
    const auto &readonly=static_cast<const UWorld&>(world);const auto created=world.GetWorldGenInputState().GetInputSourceSnapshot();
    report["create_source"]={{"supported",created.payload.supported},{"active_loaded",UObjectFeatureConfigStorage::IsLoaded()},
      {"sections",readonly.GetWorldGenSets().VegetationSections.size()},{"resolved",readonly.GetResolvedObjectFeatures().Vegetation.size()}};
    require(created.payload.supported&&readonly.GetWorldGenSets().VegetationSections.count("default")==1&&readonly.GetResolvedObjectFeatures().Vegetation.size()==1,"actual_cooperative_create_init_uses_sourced_defaults");
    const auto before=world.GetWorldGenInputState().GetInputSourceSnapshot();(void)readonly.GetWorldGenSets().Terrain.size();(void)readonly.GetResolvedObjectFeatures().Structures.size();
    require(world.GetWorldGenInputState().GetInputSourceSnapshot().revision==before.revision&&world.GetWorldGenInputState().GetInputSourceSnapshot().payload.supported,"const_world_reads_keep_source");
    {auto containing=std::make_shared<UWorld>(nullptr,nullptr);auto inlineOwner=std::shared_ptr<const WorldGenInputState>(containing,&containing->GetWorldGenInputState());
      auto typed=ReadWorldInputsInputFamily(inlineOwner);const bool known=typed.Current().supported&&typed.ObjectIdentity()==inlineOwner.get();inlineOwner.reset();containing.reset();
      require(known&&!typed.Current().supported,"typed_inline_state_uses_real_containing_world_control");}
    WorldGenSets sets;WorldGenObjectEntry entry;entry.ObjectName=std::string(257,'s');entry.Biomes={"plains"};entry.Spacing=17;sets.VegetationSections["world"].Entries={entry};sets.Terrain["surface"].Block="stone";
    world.SetWorldGenSets(sets);const auto &context=WorldOwnedStorageProbe::Context(world);const auto installed=world.GetWorldGenInputState().GetInputSourceSnapshot();
    require(installed.payload.supported&&readonly.GetWorldGenSets().VegetationSections.at("world").Entries[0].ObjectName==entry.ObjectName&&context.ObjectFeatures==&readonly.GetResolvedObjectFeatures()&&WorldOwnedStorageProbe::Source(world).borrowed_context_matches,"actual_set_rebuild_and_primary_borrow_same_resolved_value");
    world.SetWorldName("WorldInputs source fixture"); // Init-only create has not reached PostCreate's name publication.
    const auto file=root/"world_data.json";WorldInputsWorldBindingProbe::Save(world,file.string());Json written;{std::ifstream input(file);input>>written;}
    require(written.at("worldgen_sets").at("objects").at("vegetation").contains("world"),"actual_save_world_data_writes_private_settings");
    written["worldgen_sets"]["terrain"]["surface"]["block"]=std::string(257,'l');{std::ofstream stream(file);stream<<written.dump();}
    WorldInputsWorldBindingProbe::Load(world,file.string());const auto loaded=world.GetWorldGenInputState().GetInputSourceSnapshot();
    require(loaded.payload.supported&&readonly.GetWorldGenSets().Terrain.at("surface").Block==std::string(257,'l')&&readonly.GetResolvedObjectFeatures().Vegetation[0].ObjectName==entry.ObjectName,"actual_load_world_data_parses_and_resolves_same_state");
    const WorldGenSets *inputs[]={&readonly.GetWorldGenSets()};const auto census=MeasureSourceInputStorage(inputs,1);const auto settingsSource=world.GetWorldGenInputState().SettingsPayload();
    require(settingsSource.supported&&settingsSource.requested==census.RequestedHeapComponents(),"world_settings_source_matches_independent_current_storage");
    WorldGenSets ordered;ordered.VegetationSections.rehash(8);
    for(size_t n=0;n<4096&&ordered.VegetationSections.size()<6;++n){const auto key="section"+std::to_string(n);
      if(ordered.VegetationSections.bucket(key)==0){auto row=entry;row.ObjectName=key;ordered.VegetationSections[key].Entries={row};}}
    if(ordered.VegetationSections.size()!=6)throw std::runtime_error("six finite collision keys unavailable");
    const auto standardCopy=ordered;const auto expectedOrder=ResolveObjectFeatures(standardCopy,*features,world.GetProceduralSettings().WorldGenProfileVersion);
    world.SetWorldGenSets(ordered);bool sameOrder=readonly.GetResolvedObjectFeatures().Vegetation.size()==expectedOrder.Vegetation.size();
    report["rule_order"]={{"expected",Json::array()},{"actual",Json::array()}};
    for(const auto &row:expectedOrder.Vegetation)report["rule_order"]["expected"].push_back(row.ObjectName);
    for(const auto &row:readonly.GetResolvedObjectFeatures().Vegetation)report["rule_order"]["actual"].push_back(row.ObjectName);
    for(size_t n=0;sameOrder&&n<expectedOrder.Vegetation.size();++n)sameOrder=readonly.GetResolvedObjectFeatures().Vegetation[n].ObjectName==expectedOrder.Vegetation[n].ObjectName;
    require(sameOrder,"multisection_copy_keeps_original_iteration_and_rule_order");
    auto &escaped=world.GetWorldGenSets();escaped.Ores["edited"].Enabled=false;world.SetWorldGenSets(escaped);world.RebuildResolvedObjectFeatures();
    require(!world.GetWorldGenInputState().GetInputSourceSnapshot().payload.supported,"actual_mutable_edit_rebuild_keeps_lifetime_latch");
    escaped.Terrain["late"].Block="late_mutation";world.SetWorldGenSets(sets);
    require(!world.GetWorldGenInputState().GetInputSourceSnapshot().payload.supported,"same_address_replacement_does_not_requalify_escaped_state");
    report["status"]="PASS_SCOPED_WI2_ACTUAL_WORLD_BINDING";report["W27"]="PASS_ACTUAL_CREATE_LOAD_SET_SAVE_CONST_EDIT_PRIMARY_PATHS";report["family_qualified"]=false;
    report["state_inline"]=sizeof(WorldGenInputState);report["world_inline"]=sizeof(UWorld);
  }catch(const std::exception &e){report["status"]="FAIL";report["exception"]=e.what();}
  if(captured)*captured=report;std::ofstream file(output);file<<report.dump(2)<<'\n';return !file?2:report["status"]=="PASS_SCOPED_WI2_ACTUAL_WORLD_BINDING"?0:1;
}
} // namespace world_inputs_world_binding_fixture
} // namespace cutum
