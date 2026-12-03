#pragma once
#include "World/Core/WorldCooperativeOps.h"
#include "Core/Progress/IUProgressSink.h"
#include "WorldGen/Core/SourceInputStorageCensus.h"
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
inline int Run(const char *reportPath)
{
  using Json=nlohmann::json;const std::filesystem::path output(reportPath);
  if(std::filesystem::exists(output))return 2;Json report={{"schema","world-inputs-world-binding.v1"},{"cases",Json::array()}};
  const auto require=[&](bool good,const char *label){report["cases"].push_back({{"case",label},{"pass",good}});if(!good)throw std::runtime_error(label);};
  try{
    const auto root=output.parent_path()/(output.stem().string()+"-owned-world");require(std::filesystem::create_directory(root),"fresh_owned_world_folder");
    auto content=WorldOwnedFixtureContent(0);auto features=std::make_shared<ObjectFeatureConfig>();ObjectFeatureRule rule;rule.ObjectName=std::string(129,'w');rule.BiomeKeys={"plains"};rule.Biomes={BiomeId::Plains};
    features->Vegetation=features->GroundCover=features->Decoration=features->Structures={rule};content.Features=features;UWorldGenContentPinScope pin(content);
    auto definitions=MakePipelineStorageDefinitions();UWorld world(nullptr,nullptr);WorldOwnedStorageProbe::Prepare(world,definitions,WorldOwnedFixtureSettings(0));world.SetWorldFolderPath(root.string());
    UWorldCooperativeSession create;UNullProgressSink sink;create.BeginCreate(world,"WorldInputs source fixture",false);create.Tick(world,sink,1);create.CancelBackgroundWorkers();create.Cancel();
    const auto &readonly=static_cast<const UWorld&>(world);const auto created=world.GetWorldGenInputState().GetInputSourceSnapshot();
    require(created.payload.supported&&readonly.GetWorldGenSets().VegetationSections.count("default")==1&&readonly.GetResolvedObjectFeatures().Vegetation.size()==1,"actual_cooperative_create_init_uses_sourced_defaults");
    const auto before=world.GetWorldGenInputState().GetInputSourceSnapshot();(void)readonly.GetWorldGenSets().Terrain.size();(void)readonly.GetResolvedObjectFeatures().Structures.size();
    require(world.GetWorldGenInputState().GetInputSourceSnapshot().revision==before.revision&&world.GetWorldGenInputState().GetInputSourceSnapshot().payload.supported,"const_world_reads_keep_source");
    WorldGenSets sets;WorldGenObjectEntry entry;entry.ObjectName=std::string(257,'s');entry.Biomes={"plains"};entry.Spacing=17;sets.VegetationSections["world"].Entries={entry};sets.Terrain["surface"].Block="stone";
    world.SetWorldGenSets(sets);const auto &context=WorldOwnedStorageProbe::Context(world);const auto installed=world.GetWorldGenInputState().GetInputSourceSnapshot();
    require(installed.payload.supported&&readonly.GetWorldGenSets().VegetationSections.at("world").Entries[0].ObjectName==entry.ObjectName&&context.ObjectFeatures==&readonly.GetResolvedObjectFeatures()&&WorldOwnedStorageProbe::Source(world).borrowed_context_matches,"actual_set_rebuild_and_primary_borrow_same_resolved_value");
    const auto file=root/"world_data.json";WorldInputsWorldBindingProbe::Save(world,file.string());Json written;{std::ifstream input(file);input>>written;}
    require(written.at("worldgen_sets").at("objects").at("vegetation").contains("world"),"actual_save_world_data_writes_private_settings");
    written["worldgen_sets"]["terrain"]["surface"]["block"]=std::string(257,'l');{std::ofstream stream(file);stream<<written.dump();}
    WorldInputsWorldBindingProbe::Load(world,file.string());const auto loaded=world.GetWorldGenInputState().GetInputSourceSnapshot();
    require(loaded.payload.supported&&readonly.GetWorldGenSets().Terrain.at("surface").Block==std::string(257,'l')&&readonly.GetResolvedObjectFeatures().Vegetation[0].ObjectName==entry.ObjectName,"actual_load_world_data_parses_and_resolves_same_state");
    const WorldGenSets *inputs[]={&readonly.GetWorldGenSets()};const auto census=MeasureSourceInputStorage(inputs,1);const auto settingsSource=world.GetWorldGenInputState().SettingsPayload();
    require(settingsSource.supported&&settingsSource.requested==census.RequestedHeapComponents(),"world_settings_source_matches_independent_current_storage");
    auto &escaped=world.GetWorldGenSets();escaped.Ores["edited"].Enabled=false;world.SetWorldGenSets(escaped);world.RebuildResolvedObjectFeatures();
    require(!world.GetWorldGenInputState().GetInputSourceSnapshot().payload.supported,"actual_mutable_edit_rebuild_keeps_lifetime_latch");
    escaped.Terrain["late"].Block="late_mutation";world.SetWorldGenSets(sets);
    require(!world.GetWorldGenInputState().GetInputSourceSnapshot().payload.supported,"same_address_replacement_does_not_requalify_escaped_state");
    report["status"]="PASS_SCOPED_WI2_ACTUAL_WORLD_BINDING";report["W27"]="PASS_ACTUAL_CREATE_LOAD_SET_SAVE_CONST_EDIT_PRIMARY_PATHS";report["family_qualified"]=false;
    report["state_inline"]=sizeof(WorldGenInputState);report["world_inline"]=sizeof(UWorld);
  }catch(const std::exception &e){report["status"]="FAIL";report["exception"]=e.what();}
  std::ofstream file(output);file<<report.dump(2)<<'\n';return !file?2:report["status"]=="PASS_SCOPED_WI2_ACTUAL_WORLD_BINDING"?0:1;
}
} // namespace world_inputs_world_binding_fixture
} // namespace cutum
