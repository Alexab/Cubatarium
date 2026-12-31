#pragma once
#include "WorldGen/Core/WorldGenInputState.h"
#include "Diagnostics/MemoryAccounting/SourceInputStorageCensus.h"
#include "WorldGen/Core/WorldGenContentPin.h"
#include "Test/PrefabLibraryInputSourceFixture.h"
#include <optional>
#include <fstream>
namespace cutum::world_inputs_source_fixture
{
using Json=nlohmann::json;
using WorldCaseRunner=int(*)(const char*,Json*);
inline int RunFull(const char*,WorldCaseRunner=nullptr);
inline int RunBoundary(const char*,Json* = nullptr);
// Exact independent field oracle reused from the accepted settings fixture.
static bool SameRule(const ObjectFeatureRule &a,const ObjectFeatureRule &b)
{
  // Independent field oracle includes every authored dynamic/scalar field.
  return a.ObjectName==b.ObjectName && a.Biomes==b.Biomes && a.BiomeKeys==b.BiomeKeys &&
    a.Spacing==b.Spacing && a.Weight==b.Weight && a.ChancePerColumn==b.ChancePerColumn &&
    a.SeedOffset==b.SeedOffset && a.PlacementYOffset==b.PlacementYOffset && a.SubBiomes==b.SubBiomes &&
    a.Mode==b.Mode && a.Scatter.BlockName==b.Scatter.BlockName && a.Scatter.Attempts==b.Scatter.Attempts &&
    a.Scatter.Radius==b.Scatter.Radius && a.Scatter.DyOffset==b.Scatter.DyOffset && a.Scatter.MaxPerChunk==b.Scatter.MaxPerChunk &&
    a.Surface.Kind==b.Surface.Kind && a.Surface.NearWaterRadius==b.Surface.NearWaterRadius &&
    a.Tree.HeightMin==b.Tree.HeightMin && a.Tree.HeightMax==b.Tree.HeightMax &&
    a.Tree.CrownRadiusX==b.Tree.CrownRadiusX && a.Tree.CrownRadiusZ==b.Tree.CrownRadiusZ && a.Tree.CrownHeight==b.Tree.CrownHeight &&
    a.Tree.BranchCount==b.Tree.BranchCount && a.Tree.CrownLobes==b.Tree.CrownLobes && a.Tree.LeafDensity==b.Tree.LeafDensity &&
    a.Tree.RootChance==b.Tree.RootChance && a.Tree.CrownIrregularity==b.Tree.CrownIrregularity && a.Tree.CrownShape==b.Tree.CrownShape &&
    a.Tree.TrunkBlock==b.Tree.TrunkBlock && a.Tree.LeavesBlock==b.Tree.LeavesBlock &&
    a.Shrub.HeightMin==b.Shrub.HeightMin && a.Shrub.HeightMax==b.Shrub.HeightMax &&
    a.Shrub.RadiusX==b.Shrub.RadiusX && a.Shrub.RadiusZ==b.Shrub.RadiusZ && a.Shrub.LobeCount==b.Shrub.LobeCount &&
    a.Shrub.LeafDensity==b.Shrub.LeafDensity && a.Shrub.CrownIrregularity==b.Shrub.CrownIrregularity && a.Shrub.AccentChance==b.Shrub.AccentChance &&
    a.Shrub.StemBlock==b.Shrub.StemBlock && a.Shrub.LeavesBlock==b.Shrub.LeavesBlock && a.Shrub.AccentBlock==b.Shrub.AccentBlock &&
    a.Ecology.HasTemperatureRange==b.Ecology.HasTemperatureRange && a.Ecology.HasMoistureRange==b.Ecology.HasMoistureRange &&
    a.Ecology.TemperatureMin==b.Ecology.TemperatureMin && a.Ecology.TemperatureMax==b.Ecology.TemperatureMax &&
    a.Ecology.MoistureMin==b.Ecology.MoistureMin && a.Ecology.MoistureMax==b.Ecology.MoistureMax &&
    a.Ecology.ElevationRef==b.Ecology.ElevationRef && a.Ecology.MinElevation==b.Ecology.MinElevation &&
    a.Ecology.MaxElevation==b.Ecology.MaxElevation && a.Ecology.MaxSlope==b.Ecology.MaxSlope;
}
static ObjectFeatureRule EntryForComparison(const WorldGenObjectEntry &entry)
{
  ObjectFeatureRule r;r.ObjectName=entry.ObjectName;r.BiomeKeys=entry.Biomes;
  r.Spacing=entry.Spacing;r.Weight=entry.Weight;r.ChancePerColumn=entry.ChancePerColumn;
  r.SeedOffset=entry.SeedOffset;r.PlacementYOffset=entry.PlacementYOffset;r.Mode=entry.Mode;
  r.Scatter=entry.Scatter;r.Surface=entry.Surface;r.Tree=entry.Tree;r.Shrub=entry.Shrub;r.Ecology=entry.Ecology;
  return r;
}
static bool SameSets(const WorldGenSets &a,const WorldGenSets &b)
{
  const auto pool=[](const auto &left,const auto &right) {
    if(left.size()!=right.size()) return false;
    for(const auto &section:left) {
      const auto found=right.find(section.first);if(found==right.end() || section.second.Entries.size()!=found->second.Entries.size()) return false;
      for(size_t i=0;i<section.second.Entries.size();++i) {
        const auto &x=section.second.Entries[i],&y=found->second.Entries[i];
        if(x.SubBiomes!=y.SubBiomes || !SameRule(EntryForComparison(x),EntryForComparison(y))) return false;
      }
    }return true;
  };
  if(a.SchemaVersion!=b.SchemaVersion || !pool(a.VegetationSections,b.VegetationSections) ||
      !pool(a.GroundCoverSections,b.GroundCoverSections) || !pool(a.DecorationSections,b.DecorationSections) ||
      !pool(a.StructureSections,b.StructureSections) || a.Terrain.size()!=b.Terrain.size() || a.Ores.size()!=b.Ores.size()) return false;
  for(const auto &x:a.Terrain) {auto it=b.Terrain.find(x.first);if(it==b.Terrain.end() || x.second.Block!=it->second.Block) return false;}
  for(const auto &x:a.Ores) {auto it=b.Ores.find(x.first);if(it==b.Ores.end() || x.second.Enabled!=it->second.Enabled || x.second.DensityMultiplier!=it->second.DensityMultiplier) return false;}
  return true;
}

struct Measured {bool exact{},values{},retired{};size_t bytes{},attempts{};NameStorageEnvelope source;};
template<class Operation,class Oracle> Measured Observe(Operation operation,Oracle oracle)
{
  std::optional<WorldGenInputState> state;observation::Counts count;
  {observation::Scope epoch;state.emplace();operation(*state);count=observation::Snapshot();}
  Measured m;m.source=state->SettingsPayload();m.bytes=count.live;m.attempts=count.attempts;
  m.values=oracle(state->Settings());m.exact=m.source.supported&&!m.source.overflow&&m.source.requested==m.bytes;
  state.reset();const auto end=observation::Snapshot();m.retired=!end.live&&!end.blocks;return m;
}
inline Json Receipt(const Measured &m)
{return {{"pass",m.exact&&m.values&&m.retired},{"supported",m.source.supported},{"source",m.source.requested},{"live",m.bytes},{"attempts",m.attempts},{"values",m.values},{"retired",m.retired}};}
inline bool CensusExact(const WorldGenInputState &state)
{
  const auto source=state.SettingsPayload();const WorldGenSets *sets[]={&state.Settings()};const auto census=MeasureSourceInputStorage(sets,1);
  return source.supported&&!source.overflow&&!census.overflow&&source.requested==census.RequestedHeapComponents();
}
static bool Verify(const ObjectFeatureConfig &actual,const ObjectFeatureConfig &expected)
{
  const auto pool=[](const auto &a,const auto &b) {
    return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),SameRule);
  };
  return pool(actual.Vegetation,expected.Vegetation) && pool(actual.GroundCover,expected.GroundCover) &&
    pool(actual.Decoration,expected.Decoration) && pool(actual.Structures,expected.Structures) &&
    actual.CaveFeatures.size()==1 && actual.CaveFeatures[0].BiomeKeyName==expected.CaveFeatures[0].BiomeKeyName &&
    actual.CaveFeatures[0].BlockName==expected.CaveFeatures[0].BlockName &&
    actual.CaveFeatures[0].Biome==expected.CaveFeatures[0].Biome && actual.CaveFeatures[0].Kind==expected.CaveFeatures[0].Kind &&
    actual.CaveFeatures[0].Radius==expected.CaveFeatures[0].Radius && actual.CaveFeatures[0].MaxHeight==expected.CaveFeatures[0].MaxHeight &&
    actual.CaveFeatures[0].SeedOffset==expected.CaveFeatures[0].SeedOffset &&
    actual.CaveFeatures[0].Chance==expected.CaveFeatures[0].Chance &&
    actual.VegetationDistribution.RegionalNoiseScale==expected.VegetationDistribution.RegionalNoiseScale &&
    actual.VegetationDistribution.MinDensityMultiplier==expected.VegetationDistribution.MinDensityMultiplier &&
    actual.VegetationDistribution.MaxDensityMultiplier==expected.VegetationDistribution.MaxDensityMultiplier &&
    actual.GroundCoverDistribution.RegionalNoiseScale==expected.GroundCoverDistribution.RegionalNoiseScale &&
    actual.GroundCoverDistribution.MinDensityMultiplier==expected.GroundCoverDistribution.MinDensityMultiplier &&
    actual.GroundCoverDistribution.MaxDensityMultiplier==expected.GroundCoverDistribution.MaxDensityMultiplier &&
    actual.structureCellSize==expected.structureCellSize && actual.structureChancePerCell==expected.structureChancePerCell &&
    actual.structureMinSpacing==expected.structureMinSpacing && !actual.Diagnostics.Snapshot();
}

inline int RunResolved(const char *reportPath,Json *captured=nullptr)
{
  const std::filesystem::path output(reportPath);if(std::filesystem::exists(output))return 2;
  Json report={{"schema","world-inputs-resolved-source.v1"},{"phase","WI2"},{"observations",Json::array()},{"cases",Json::array()}};size_t failures=0;
  const auto check=[&](const char *id,bool good){report["cases"].push_back({{"id",id},{"pass",good}});if(!good)++failures;};
  try{
    (void)BiomeIdFromString("plains");ObjectFeatureConfig global;ObjectFeatureRule rule;rule.ObjectName="selected";rule.Biomes={BiomeId::Plains};rule.BiomeKeys={"plains"};rule.SubBiomes={SubBiomeIdFromString("none")};
    rule.Spacing=17;rule.Weight=7;rule.ChancePerColumn=13;rule.SeedOffset=29;rule.PlacementYOffset=-4;
    rule.Tree.TrunkBlock=std::string(129,'t');rule.Shrub.AccentBlock=std::string(257,'a');rule.Ecology.MinElevation=-47;rule.Ecology.MaxElevation=61;
    global.Vegetation=global.GroundCover=global.Decoration=global.Structures={rule};CaveFeatureRule cave;cave.BiomeKeyName=std::string(95,'k');cave.BlockName=std::string(151,'c');cave.Chance=77;global.CaveFeatures={cave};
    global.VegetationDistribution={0.3f,0.4f,0.9f};global.GroundCoverDistribution={0.2f,0.6f,1.4f};global.structureCellSize=83;global.structureChancePerCell=19;global.structureMinSpacing=151;
    const auto observe=[&](const char *label,const WorldGenSets &sets,const ObjectFeatureConfig &input,const ObjectFeatureConfig &expected,int profile,size_t ceiling=SIZE_MAX){
      std::optional<WorldGenInputState> state;bool good=true;observation::Counts count;
      {observation::Scope epoch(SIZE_MAX,ceiling);try{state.emplace();state->AssignCopy(sets);state->RebuildResolved(input,profile);}catch(const std::bad_alloc &){good=false;}count=observation::Snapshot();}
      NameStorageEnvelope source;if(good){source=state->GetInputSourceSnapshot().payload;good=source.supported&&!source.overflow&&source.requested==count.live&&Verify(state->ResolvedFeatures(),expected);}
      state.reset();const auto end=observation::Snapshot();good=good&&!end.live&&!end.blocks;
      report["observations"].push_back({{"label",label},{"pass",good},{"source",source.requested},{"live",count.live},{"attempts",count.attempts},{"retired",!end.live&&!end.blocks}});return good;
    };
    bool combinations=true;
    for(int schema=1;schema<=3;++schema)for(int mask=0;mask<16;++mask){WorldGenSets sets;sets.SchemaVersion=schema;WorldGenObjectEntry e;e.ObjectName=rule.ObjectName;e.Biomes={"plains"};e.SubBiomes={"none"};
      e.Spacing=rule.Spacing;e.Weight=rule.Weight;e.ChancePerColumn=rule.ChancePerColumn;e.SeedOffset=rule.SeedOffset;e.PlacementYOffset=rule.PlacementYOffset;e.Tree=rule.Tree;e.Shrub=rule.Shrub;e.Ecology=rule.Ecology;
      auto input=global;const auto select=[&](int bit,auto &sections,auto &fallback){if(mask&(1<<bit)){sections["selected"].Entries={e,WorldGenObjectEntry{}};fallback[0].ObjectName=std::string(256*1024,'z');}};
      select(0,sets.VegetationSections,input.Vegetation);select(1,sets.GroundCoverSections,input.GroundCover);select(2,sets.DecorationSections,input.Decoration);select(3,sets.StructureSections,input.Structures);
      const auto label="schema"+std::to_string(schema)+"_mask"+std::to_string(mask);combinations=observe(label.c_str(),sets,input,global,2,64*1024)&&combinations;
    }check("W13",combinations);
    bool selection=true;{
      WorldGenSets sets;sets.VegetationSections["invalid"].Entries={WorldGenObjectEntry{}};auto input=global;input.Vegetation[0].ObjectName=std::string(256*1024,'z');auto expected=global;expected.Vegetation.clear();selection=observe("invalid_pool_suppresses_fallback",sets,input,expected,2,64*1024);
    }check("W14",selection&&combinations);
    bool legacy=true;{
      WorldGenSets sets;sets.SchemaVersion=1;WorldGenObjectEntry e;e.ObjectName="selected";e.Spacing=41;e.Biomes={"custom"};e.Mode=ObjectFeatureRuleMode::Object;sets.VegetationSections["legacy"].Entries={e};
      auto input=global;input.Vegetation[0].Mode=ObjectFeatureRuleMode::ProceduralTree;input.Vegetation[0].Tree.TrunkBlock=std::string(8193,'u');input.Vegetation[0].Shrub.AccentBlock=std::string(4097,'j');
      auto expected=global;ObjectFeatureRule r;r.ObjectName=e.ObjectName;r.Spacing=e.Spacing;r.BiomeKeys=e.Biomes;r.Mode=input.Vegetation[0].Mode;r.Tree=input.Vegetation[0].Tree;r.Shrub=input.Vegetation[0].Shrub;r.Ecology=input.Vegetation[0].Ecology;r.Surface=input.Vegetation[0].Surface;expected.Vegetation={r};legacy=observe("legacy_object_replacement",sets,input,expected,2);
      sets.VegetationSections.clear();e.Mode=ObjectFeatureRuleMode::ScatterBlocks;e.Scatter.BlockName="stone";e.ObjectName.clear();sets.DecorationSections["scatter"].Entries={e};input=global;auto authored=rule;authored.Mode=e.Mode;authored.Scatter.BlockName="stone";authored.Tree.TrunkBlock=std::string(7001,'s');input.Decoration.push_back(authored);
      expected=global;r=ObjectFeatureRule{};r.Mode=e.Mode;r.Scatter=e.Scatter;r.Spacing=e.Spacing;r.BiomeKeys=e.Biomes;r.Tree=authored.Tree;r.Shrub=authored.Shrub;r.Ecology=authored.Ecology;r.Surface=authored.Surface;expected.Decoration={r};legacy=observe("legacy_scatter_replacement",sets,input,expected,2)&&legacy;
    }check("W15",legacy);
    bool diagnostic=true;{
      std::optional<WorldGenInputState> state;std::shared_ptr<ObjectFeatureDiagnosticCatalog> child;WorldGenInputSourceSnapshot initial,numeric,replacement;size_t before{},after{};
      {observation::Scope epoch;state.emplace();state->RebuildResolved(global,2);const auto &resolved=state->ResolvedFeatures();child=resolved.Diagnostics.Get(resolved.Decoration);initial=state->GetInputSourceSnapshot();
        diagnostic=initial.payload.supported&&initial.diagnostic_factory==sizeof(std::_Ref_count_obj2<ObjectFeatureDiagnosticCatalog>)&&initial.payload.requested==observation::Snapshot().live;
        ObjectFeatureRuleCounters cell;cell.placed=3;child->Accumulate(&cell,1);child->MarkMissing(0);before=observation::Snapshot().attempts;observation::State.fail_after=before;numeric=state->GetInputSourceSnapshot();after=observation::Snapshot().attempts;observation::State.fail_after=SIZE_MAX;
        diagnostic=diagnostic&&numeric.revision==initial.revision&&numeric.diagnostic_revision==initial.diagnostic_revision&&numeric.diagnostic_identity==initial.diagnostic_identity&&numeric.payload.requested==initial.payload.requested&&before==after;
        state->RebuildResolved(global,2);replacement=state->GetInputSourceSnapshot();diagnostic=diagnostic&&replacement.revision!=initial.revision&&!replacement.diagnostic_identity;child.reset();diagnostic=diagnostic&&replacement.payload.requested==observation::Snapshot().live;
      }
      state.reset();diagnostic=diagnostic&&!observation::Snapshot().live&&!observation::Snapshot().blocks;
      report["diagnostic"]={{"pass",diagnostic},{"factory_included_once",initial.diagnostic_factory},{"capture_requests",after-before},{"revision_before",initial.revision},{"revision_after",replacement.revision}};
    }check("W16",diagnostic);
    bool refusal=true;{
      WorldGenSets sets;auto next=global;next.Vegetation[0].ObjectName=std::string(5001,'n');next.Decoration[0].Tree.TrunkBlock=std::string(8193,'p');std::optional<WorldGenInputState> state;state.emplace();state->RebuildResolved(global,2);observation::Counts baseline;
      {observation::Scope epoch;state->RebuildResolved(next,2);baseline=observation::Snapshot();}state.reset();bool retired=!observation::Snapshot().live&&!observation::Snapshot().blocks;
      state.emplace();state->RebuildResolved(global,2);const auto old=state->GetInputSourceSnapshot();bool caught=false;
      {observation::Scope epoch(baseline.attempts-1);try{state->RebuildResolved(next,2);}catch(const std::bad_alloc &){caught=true;}}
      const auto kept=state->GetInputSourceSnapshot();const bool preserved=caught&&Verify(state->ResolvedFeatures(),global)&&kept.revision==old.revision&&kept.payload.requested==old.payload.requested&&kept.payload.supported;
      retired=retired&&!observation::Snapshot().live&&!observation::Snapshot().blocks;
      {observation::Scope epoch;state->RebuildResolved(next,2);}const bool retry=Verify(state->ResolvedFeatures(),next)&&state->GetInputSourceSnapshot().payload.supported;state.reset();retired=retired&&!observation::Snapshot().live&&!observation::Snapshot().blocks;
      refusal=baseline.attempts>0&&preserved&&retry&&retired;report["resolver_refusal"]={{"attempts",baseline.attempts},{"offset",baseline.attempts-1},{"caught",caught},{"preserved",preserved},{"retry",retry},{"retired",retired},{"pass",refusal}};
    }check("W21_RESOLVER",refusal);
    check("W26",sizeof(WorldGenSets)==392&&sizeof(WorldGenObjectEntry)==448&&sizeof(ObjectFeatureConfig)==176&&sizeof(WorldGenInputState)==680&&sizeof(CatalogInputVersionSource)==136&&sizeof(CatalogSourcedInputProfiles)==1240);
    report["layout"]={{"state",sizeof(WorldGenInputState)},{"public_values",sizeof(WorldGenSets)+sizeof(ObjectFeatureConfig)},{"inline_metadata",sizeof(WorldGenInputState)-sizeof(WorldGenSets)-sizeof(ObjectFeatureConfig)}};
  }catch(const std::exception &e){++failures;report["exception"]=e.what();}
  report["status"]=failures?"FAIL":"PASS_SCOPED_WI2_RESOLVED_PRODUCERS";report["failures"]=failures;report["W27"]="SEPARATE_ACTUAL_WORLD_CONSUMER";report["family_qualified"]=false;if(captured)*captured=report;std::ofstream file(output);file<<report.dump(2)<<'\n';return !file?2:failures?1:0;
}

inline int Run(const char *reportPath,const char *phase,Json *captured=nullptr)
{
  if(!reportPath||!phase)return 2;
  if(std::string(phase)=="CONTROL")return RunBoundary(reportPath,captured);
  if(std::string(phase)=="WI2")return RunResolved(reportPath,captured);
  if(std::string(phase)!="WI1")return 2;
  const std::filesystem::path output(reportPath);if(std::filesystem::exists(output))return 2;
  Json report={{"schema","world-inputs-source.v1"},{"phase","WI1"},{"cases",Json::array()},{"observations",Json::array()}};
  size_t failures=0;std::array<bool,28> executed{},passed{};const auto check=[&](size_t n,bool good){executed[n-1]=true;passed[n-1]=good;if(!good)++failures;};
  try{
    (void)UObjectFeatureTypeRegistry::Find("object");(void)BiomeIdFromString("plains");(void)SubBiomeIdFromString("woodland");
    const auto empty=Observe([](auto &){},[](const auto &s){return s.VegetationSections.empty()&&s.Terrain.empty()&&s.Ores.empty();});
    report["observations"].push_back({{"case","empty"},{"receipt",Receipt(empty)}});check(1,empty.exact&&empty.values&&empty.retired);
    Json entries=Json::array();std::vector<WorldGenObjectEntry> expectedEntries;
    for(int mode=0;mode<4;++mode){const char *names[]={"object","scatter_blocks","procedural_tree","procedural_shrub"};
      Json item={{"mode",names[mode]},{"object",std::string(129,'o')},{"species",std::string(129,'o')},{"block",std::string(257,'b')},
        {"spacing",17},{"weight",7},{"chance_per_column",13},{"seed_offset",29},{"placement_y_offset",-4},
        {"biomes",Json::array({"plains",std::string(4097,'k'),42})},{"sub_biomes",Json::array({"woodland",std::string(257,'s'),false})}};
      WorldGenObjectEntry e;e.Mode=static_cast<ObjectFeatureRuleMode>(mode);e.Spacing=17;e.Weight=7;e.ChancePerColumn=13;e.SeedOffset=29;e.PlacementYOffset=-4;
      e.Biomes={"plains",std::string(4097,'k')};e.SubBiomes={"woodland",std::string(257,'s')};
      if(mode==1)e.Scatter.BlockName=std::string(257,'b');else e.ObjectName=std::string(129,'o');
      if(mode==2){item["tree_profile"]={{"trunk_block",std::string(8193,'t')},{"leaves_block",std::string(5001,'l')}};e.Tree.TrunkBlock=std::string(8193,'t');e.Tree.LeavesBlock=std::string(5001,'l');}
      if(mode==3){item["shrub_profile"]={{"stem_block",std::string(257,'h')},{"leaves_block",std::string(513,'v')},{"accent_block",std::string(4097,'a')}};e.Shrub.StemBlock=std::string(257,'h');e.Shrub.LeavesBlock=std::string(513,'v');e.Shrub.AccentBlock=std::string(4097,'a');}
      entries.push_back(item);expectedEntries.push_back(e);
    }
    Json input={{"schema_version",3},{"objects",Json::object()},{"terrain",{{std::string(129,'r'),{{"block",std::string(5001,'d')}}}}},{"ores",{{std::string(257,'m'),{{"enabled",false},{"density_multiplier",1.25f}}}}}};
    const char *names[]={"vegetation","ground_cover","decoration","structures"};for(const char *name:names)input["objects"][name][std::string(129,'q')]["entries"]=entries;
    WorldGenSets expected;expected.VegetationSections[std::string(129,'q')].Entries=expectedEntries;expected.GroundCoverSections=expected.VegetationSections;expected.DecorationSections=expected.VegetationSections;expected.StructureSections=expected.VegetationSections;
    expected.Terrain[std::string(129,'r')].Block=std::string(5001,'d');expected.Ores[std::string(257,'m')]={false,1.25f};
    std::string error;bool parsePass=true;
    for(int schema=1;schema<=3;++schema){auto data=input;data["schema_version"]=schema;auto oracle=expected;oracle.SchemaVersion=schema;
      const auto m=Observe([&](auto &s){if(!s.ParseSettings(data,error))throw std::runtime_error("parse unexpectedly refused");},[&](const auto &s){return SameSets(s,oracle);});
      parsePass=parsePass&&m.exact&&m.values&&m.retired;report["observations"].push_back({{"case","parse_schema"+std::to_string(schema)},{"receipt",Receipt(m)}});
    }check(2,parsePass);
    bool ignored=true;{auto data=input;data["objects"]["vegetation"][std::string(129,'q')]["entries"].push_back({{"mode","unknown"}});data["objects"]["vegetation"][std::string(129,'q')]["entries"].push_back({{"mode","object"}});
      WorldGenInputState s;ignored=s.ParseSettings(data,error)&&SameSets(s.Settings(),expected)&&CensusExact(s);}
    for(const auto &bad:std::vector<Json>{nullptr,Json::array(),Json::object(),Json{{"schema_version",4}},Json{{"schema_version","wrong"}},Json{{"schema_version",3},{"terrain",{{"bad",42}}}}}){
      WorldGenInputState s;s.AssignCopy(expected);bool returned=false;try{returned=s.ParseSettings(bad,error);}catch(const Json::exception &){}ignored=ignored&&!returned&&!s.SettingsPayload().supported;}
    std::string().swap(error);check(3,ignored);
    auto wide=input;wide["objects"]["vegetation"][std::string(129,'q')]["entries"]=Json::array();auto wideOracle=expected;wideOracle.VegetationSections[std::string(129,'q')].Entries.clear();
    for(size_t n=0;n<257;++n){wide["objects"]["vegetation"][std::string(129,'q')]["entries"].push_back(entries[n%4]);wideOracle.VegetationSections[std::string(129,'q')].Entries.push_back(expectedEntries[n%4]);}
    const auto wm=Observe([&](auto &s){s.ParseSettings(wide,error);},[&](const auto &s){return SameSets(s,wideOracle);});check(4,wm.exact&&wm.values&&wm.retired);report["observations"].push_back({{"case","wide257"},{"receipt",Receipt(wm)}});
    Json rehash={{"schema_version",3}};WorldGenSets rehashOracle;
    for(size_t n=0;n<257;++n){auto key=std::string(81,'x')+std::to_string(n);rehash["objects"]["vegetation"][key]["entries"]=Json::array({entries[0]});rehashOracle.VegetationSections[key].Entries={expectedEntries[0]};rehash["terrain"][key]={{"block",std::string(257,'b')}};rehashOracle.Terrain[key].Block=std::string(257,'b');rehash["ores"][key]={{"enabled",true}};rehashOracle.Ores[key]={};}
    const auto hm=Observe([&](auto &s){s.ParseSettings(rehash,error);},[&](const auto &s){return SameSets(s,rehashOracle);});check(5,hm.exact&&hm.values&&hm.retired);report["observations"].push_back({{"case","rehash257"},{"receipt",Receipt(hm)}});
    const bool unloaded=!UObjectFeatureConfigStorage::IsLoaded();const auto defaultsEmpty=Observe([](auto &s){s.AssignDefaults();},[](const auto &s){return s.VegetationSections.empty();});
    const auto fixture=output.parent_path()/(output.stem().string()+"-features.json");Json features;for(const char *name:names)features[name]=entries;
    {std::ofstream file(fixture);file<<features.dump();if(!file)throw std::runtime_error("feature fixture write");}
    if(!UObjectFeatureConfigStorage::LoadFromFile(fixture))throw std::runtime_error("actual defaults load");std::filesystem::remove(fixture);
    const auto defaultOracle=BuildDefaultWorldGenSets();const auto dm=Observe([](auto &s){s.AssignDefaults();},[&](const auto &s){return SameSets(s,defaultOracle);});
    bool enumPass=false;{auto cfg=std::make_shared<ObjectFeatureConfig>();ObjectFeatureRule e;e.ObjectName="enum_source";e.Biomes={BiomeId::Plains,BiomeId::Invalid};e.SubBiomes={SubBiomeId::Woodland};cfg->Vegetation={e};WorldGenContentSnapshot content;content.Features=cfg;UWorldGenContentPinScope pin(content);
      const auto oracle=BuildDefaultWorldGenSets();const auto m=Observe([](auto &s){s.AssignDefaults();},[&](const auto &s){return SameSets(s,oracle)&&s.VegetationSections.at("default").Entries[0].Biomes==std::vector<std::string>{"plains"};});enumPass=m.exact&&m.values&&m.retired;}
    check(6,unloaded&&defaultsEmpty.exact&&defaultsEmpty.values&&defaultsEmpty.retired&&dm.exact&&dm.values&&dm.retired&&enumPass);report["observations"].push_back({{"case","default_loaded"},{"receipt",Receipt(dm)}});
    auto spare=expected;auto &sp=spare.VegetationSections.begin()->second.Entries;sp.reserve(513);sp[0].ObjectName.reserve(256*1024);sp[0].Biomes.reserve(513);sp[0].Biomes[0].reserve(256*1024);spare.VegetationSections.rehash(1024);
    const auto cm=Observe([&](auto &s){s.AssignCopy(spare);},[&](const auto &s){return SameSets(s,spare)&&s.VegetationSections.begin()->second.Entries[0].ObjectName.capacity()<sp[0].ObjectName.capacity();});check(7,cm.exact&&cm.values&&cm.retired);report["observations"].push_back({{"case","copy_spare"},{"receipt",Receipt(cm)}});
    const auto am=Observe([&](auto &s){s.AssignCopy(wideOracle);s.AssignCopy(expected);s.AssignCopy(s.Settings());},[&](const auto &s){return SameSets(s,expected);});check(8,am.exact&&am.values&&am.retired);
    {WorldGenInputState a,b;a.AssignCopy(expected);const auto revision=a.SettingsRevision();b.MoveSettingsFrom(std::move(a));check(9,SameSets(b.Settings(),expected)&&CensusExact(b)&&!a.SettingsPayload().supported&&a.SettingsRevision()!=revision);}
    check(10,!std::is_constructible_v<WorldGenInputState,WorldGenSets>&&!std::is_constructible_v<WorldGenInputState,NameStorageEnvelope>&&!std::is_copy_constructible_v<WorldGenInputState>);
    ObjectFeatureConfig authored;ObjectFeatureRule rule;rule.ObjectName=std::string(129,'o');rule.Mode=ObjectFeatureRuleMode::ProceduralTree;rule.Tree.TrunkBlock=std::string(16385,'u');rule.Tree.LeavesBlock=std::string(8193,'z');rule.Shrub.AccentBlock=std::string(8193,'j');authored.Vegetation={rule};
    bool upgrade=true;for(int schema=1;schema<=3;++schema)for(int profile=1;profile<=2;++profile){auto original=spare;original.SchemaVersion=schema;auto oracle=original;UpgradeLegacyWorldGenSetMetadata(oracle,authored,profile);
      const auto um=Observe([&](auto &s){s.AssignCopy(original);s.UpgradeSettings(authored,profile);},[&](const auto &s){return SameSets(s,oracle);});upgrade=upgrade&&um.exact&&um.values&&um.retired;
      report["observations"].push_back({{"case","upgrade"+std::to_string(schema)+"_"+std::to_string(profile)},{"receipt",Receipt(um)}});
    }check(11,upgrade);
    bool refusal=true;report["refusals"]=Json::array();auto legacy=expected;legacy.SchemaVersion=1;
    const auto operation=[&](WorldGenInputState &s,int route){if(route==0)s.ParseSettings(input,error);if(route==1)s.AssignDefaults();if(route==2)s.AssignCopy(wideOracle);if(route==3)s.UpgradeSettings(authored,2);};
    for(int route=0;route<4;++route){std::optional<WorldGenInputState> s;s.emplace();s->AssignCopy(legacy);observation::Counts normal;
      {observation::Scope epoch;operation(*s,route);normal=observation::Snapshot();}const auto oracle=s->Settings();s.reset();bool clean=!observation::Snapshot().live&&!observation::Snapshot().blocks;
      s.emplace();s->AssignCopy(legacy);const auto rev=s->SettingsRevision();bool caught=false;
      {observation::Scope epoch(normal.attempts-1);try{operation(*s,route);}catch(const std::bad_alloc &){caught=true;}}
      const bool safe=!s->SettingsPayload().supported||(SameSets(s->Settings(),legacy)&&s->SettingsRevision()==rev&&CensusExact(*s));s.reset();clean=clean&&!observation::Snapshot().live&&!observation::Snapshot().blocks;
      s.emplace();s->AssignCopy(legacy);{observation::Scope epoch;operation(*s,route);}const bool retry=SameSets(s->Settings(),oracle)&&CensusExact(*s);s.reset();clean=clean&&!observation::Snapshot().live&&!observation::Snapshot().blocks;
      const bool good=normal.attempts>0&&caught&&safe&&retry&&clean;refusal=refusal&&good;report["refusals"].push_back({{"route",route},{"attempts",normal.attempts},{"offset",normal.attempts-1},{"caught",caught},{"safe",safe},{"retry",retry},{"retired",clean},{"pass",good}});
    }check(12,refusal);check(21,refusal); // Resolver refusal belongs to WI2 and remains explicitly pending below.
    {WorldGenInputState s;s.AssignCopy(expected);auto &escaped=s.EditSettings();bool good=!s.SettingsPayload().supported;s.AssignCopy(defaultOracle);good=good&&!s.SettingsPayload().supported;
      escaped.VegetationSections["late"].Entries.push_back(expectedEntries[0]);s.UpgradeSettings(authored,2);good=good&&!s.SettingsPayload().supported;s.AssignDefaults();good=good&&!s.SettingsPayload().supported;check(17,good);
      WorldGenInputState fresh;fresh.AssignCopy(escaped);check(18,!s.SettingsPayload().supported&&CensusExact(fresh)&&SameSets(fresh.Settings(),escaped));}
    bool weak=false;{std::shared_ptr<WorldGenInputState> owner;std::weak_ptr<WorldGenInputState> key;
      {observation::Scope epoch;owner=std::make_shared<WorldGenInputState>();owner->AssignCopy(expected);key=owner;}
      owner.reset();weak=key.expired()&&observation::Snapshot().live==sizeof(std::_Ref_count_obj2<WorldGenInputState>);key.reset();weak=weak&&!observation::Snapshot().live&&!observation::Snapshot().blocks;}
    check(22,weak&&!observation::Snapshot().live&&!observation::Snapshot().blocks);
    NameStorageEnvelope overflow{SIZE_MAX,true,false};NameStorageAdd(overflow,1);uint64_t revision=UINT64_MAX;NameStorageEnvelope clock{0,true,false};AdvanceWorldInputRevision(revision,clock);
    check(24,overflow.overflow&&!overflow.supported&&clock.overflow&&!clock.supported&&revision==UINT64_MAX);
    report["resolver_refusal"]="NOT_RUN_EXPECTED_WI2_BOUNDARY";report["layout"]={{"state",sizeof(WorldGenInputState)},{"settings",sizeof(WorldGenSets)},{"entry",sizeof(WorldGenObjectEntry)},{"resolved",sizeof(ObjectFeatureConfig)},{"ledger",sizeof(WorldGenSetsRetainedSource)}};
  }catch(const std::exception &e){++failures;report["exception"]=e.what();}
  for(size_t i=0;i<28;++i){char id[8];std::snprintf(id,sizeof(id),"W%02zu",i+1);const char *status=executed[i]?(passed[i]?"PASS_SCOPED_WI1":"FAIL"):"NOT_RUN_EXPECTED_PHASE_BOUNDARY";
    if(i==20&&passed[i])status="PARTIAL_WI1_4_OF_5_ROUTES_RESOLVER_PENDING";
    report["cases"].push_back({{"id",id},{"status",status}});}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_SCOPED_WI1_SETTINGS_PRODUCERS";report["family_qualified"]=false;report["A02"]="5/9_UNCHANGED";
  report["scope"]="Actual private settings producers only. Resolved data,real UWorld integration,typed version binding and final W21 resolver refusal/full family acceptance remain WI2-WI4.";
  if(captured)*captured=report;
  std::ofstream out(output);out<<report.dump(2)<<'\n';if(!out)return 2;std::cout<<report.dump()<<'\n';return failures?1:0;
}

inline Json TypedInput(const std::string &name)
{return {{"schema_version",3},{"objects",{{"vegetation",{{"typed",{{"entries",Json::array({{{"object",name},{"biomes",Json::array({"plains",std::string(257,'b')})},{"sub_biomes",Json::array({"woodland"})}}})}}}}}}},{"terrain",{{"surface",{{"block",std::string(513,'t')}}}}}};}
inline WorldGenSets TypedOracle(const std::string &name)
{WorldGenSets sets;WorldGenObjectEntry entry;entry.ObjectName=name;entry.Biomes={"plains",std::string(257,'b')};entry.SubBiomes={"woodland"};sets.VegetationSections["typed"].Entries={entry};sets.Terrain["surface"].Block=std::string(513,'t');return sets;}
inline int RunBoundary(const char *reportPath,Json *captured)
{
  const std::filesystem::path output(reportPath);if(std::filesystem::exists(output))return 2;Json report={{"schema","world-inputs-source-boundary.v1"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](const char *name,bool good){report["checks"].push_back({{"check",name},{"pass",good}});if(!good)++failures;};
  try{const std::string name(129,'q');const auto input=TypedInput(name);const auto expected=TypedOracle(name);auto root=std::make_shared<WorldGenInputState>();std::string error;
    check("ordinary_private_parse_complete_fields",root->ParseSettings(input,error)&&SameSets(root->Settings(),expected));
    check("repeated_private_parse_complete_fields",root->ParseSettings(input,error)&&SameSets(root->Settings(),expected));
    auto profile=ReadWorldInputsInputFamily(root);const auto source=profile.Current();
    check("actual_entry_emission_qualifies_WorldInputs",source.supported&&!source.overflow&&profile.InputFamily()==CatalogInputFamily::WorldInputs);
    report["source"]=catalog_input_family_source_fixture::Envelope(source);report["source_bit"]=source.supported?16:0;
  }catch(const std::exception &e){++failures;report["exception"]=e.what();}
  report["status"]=failures?"FAIL":"PASS_SOURCE_BOUNDARY";report["failures"]=failures;report["remaining25"]="NOT_RUN_BOUNDARY_ONLY";
  if(captured)*captured=report;std::ofstream file(output);file<<report.dump(2)<<'\n';return !file?2:failures?1:0;
}
inline int RunTyped(const char *reportPath,Json *captured)
{
  namespace prior=catalog_input_family_source_fixture;namespace pf=prefab_composition_fixture;namespace pack=pack_registry_input_source_fixture;
  const std::filesystem::path output(reportPath);if(std::filesystem::exists(output))return 2;Json report={{"schema","world-inputs-typed-source.v1"},{"cases",Json::array()}};size_t failures=0;
  const auto check=[&](const char *id,bool good){report["cases"].push_back({{"id",id},{"pass",good}});if(!good)++failures;};
  try{
    const auto folder=output.parent_path()/(output.stem().string()+"-owned-files");if(!std::filesystem::create_directory(folder))throw std::runtime_error("fresh typed source root");
    std::string error;auto old=std::make_shared<WorldGenInputState>();old->ParseSettings(TypedInput("old"),error);auto oldSource=ReadWorldInputsInputFamily(old);
    auto next=std::make_shared<WorldGenInputState>();next->ParseSettings(TypedInput("new"),error);auto nextSource=ReadWorldInputsInputFamily(next);const auto originalStamp=nextSource.Stamp();
    next->AssignCopy(TypedOracle("replacement"));auto current=ReadWorldInputsInputFamily(next);
    check("W19",oldSource.Current().supported&&SameSets(old->Settings(),TypedOracle("old"))&&!nextSource.Current().supported&&current.Current().supported&&SameSets(next->Settings(),TypedOracle("replacement")));
    CatalogSourcedInputProfiles alias;const auto added=alias.Add(CatalogInputFamily::WorldInputs,current),repeated=alias.Add(CatalogInputFamily::WorldInputs,current);
    auto wrongControl=std::shared_ptr<const WorldGenInputState>(next.get(),[](const WorldGenInputState*){});auto wrong=ReadWorldInputsInputFamily(wrongControl);CatalogSourcedInputProfiles conflict;conflict.Add(CatalogInputFamily::WorldInputs,current);const auto rejected=conflict.Add(CatalogInputFamily::WorldInputs,wrong);
    CatalogSourcedInputProfiles wrongFamily;const bool family=wrongFamily.Add(CatalogInputFamily::PackRegistry,current)==CatalogSourcedInputProfiles::Result::Rejected;
    auto stamp=current.Stamp();++stamp.revision;auto childStamp=current.Stamp();childStamp.child_identity^=1;
    auto exposed=std::make_shared<WorldGenInputState>();exposed->EditSettings().Terrain["unfed"].Block="unfed";exposed->AssignCopy(old->Settings());
    ObjectFeatureConfig global;ObjectFeatureRule rule;rule.ObjectName="typed_diagnostic";rule.Tree.TrunkBlock=std::string(129,'d');global.Decoration={rule};
    next->RebuildResolved(global,2);auto diagnostic=next->ResolvedFeatures().Diagnostics.Get(next->ResolvedFeatures().Decoration);auto diagnosticProfile=ReadWorldInputsInputFamily(next);ObjectFeatureRuleCounters cell;cell.placed=7;diagnostic->Accumulate(&cell,1);diagnostic->MarkMissing(0);const bool numeric=diagnosticProfile.Current().supported;
    std::vector<ObjectFeatureRule> foreign(2);auto invalidDiagnostic=next->ResolvedFeatures().Diagnostics.Get(foreign);auto invalidSource=ReadWorldInputsInputFamily(next);const bool foreignRejected=!invalidSource.Current().supported&&!diagnosticProfile.Current().supported;
    invalidDiagnostic.reset();diagnostic.reset();next->ResolvedFeatures().Diagnostics.Get(next->ResolvedFeatures().Decoration);current=ReadWorldInputsInputFamily(next);
    auto transient=std::make_shared<WorldGenInputState>();auto expired=ReadWorldInputsInputFamily(transient);transient.reset();
    const bool identity=added==CatalogSourcedInputProfiles::Result::Added&&repeated==CatalogSourcedInputProfiles::Result::Alias&&alias.CurrentFamilies()==0&&rejected==CatalogSourcedInputProfiles::Result::Rejected&&!conflict.CurrentFamilies()&&family&&!current.Current(stamp).supported&&!current.Current(childStamp).supported&&!ReadWorldInputsInputFamily({}).Current().supported&&!ReadWorldInputsInputFamily(exposed).Current().supported&&!expired.Current().supported&&numeric&&foreignRejected;
    // The earlier alias capture intentionally expires when this mutable owner changes.
    check("W20",identity);report["identity"]={{"conflicting_controls_rejected",rejected==CatalogSourcedInputProfiles::Result::Rejected},{"numeric_update_valid",numeric},{"foreign_diagnostic_rejected",foreignRejected},{"expired_rejected",!expired.Current().supported}};
    bool retirement=false;size_t owned{},factory{},tails{};{
      std::shared_ptr<WorldGenInputState> owner;CatalogInputVersionSource profile;observation::Counts count;
      {observation::Scope epoch;owner=std::make_shared<WorldGenInputState>();owner->ParseSettings(TypedInput(std::string(129,'s')),error);owner->RebuildResolved(global,2);owner->ResolvedFeatures().Diagnostics.Get(owner->ResolvedFeatures().Decoration);profile=ReadWorldInputsInputFamily(owner);count=observation::Snapshot();}
      owned=profile.Current().requested_heap_upper;factory=sizeof(std::_Ref_count_obj2<WorldGenInputState>);const bool exact=profile.Current().supported&&owned+factory==count.live;
      owner.reset();tails=observation::Snapshot().live;const bool weak=!profile.Current().supported&&tails==factory+sizeof(std::_Ref_count_obj2<ObjectFeatureDiagnosticCatalog>);profile={};const auto end=observation::Snapshot();retirement=exact&&weak&&!end.live&&!end.blocks;
    }check("W22",retirement);report["retirement"]={{"pass",retirement},{"owned_source",owned},{"root_factory_separate",factory},{"weak_tails",tails},{"diagnostic_factory_already_in_owned",176}};
    UBlockingWorkPump::Clear();auto merge=prior::Prepare(folder/"merge");pack::MakeInput(folder/"pack",true);if(!UWorldGenPack::LoadFromDirectory((folder/"pack").string()))throw std::runtime_error("actual frame pack load");VisualLoaderSource visual(VisualLoaderKind::Rigid);auto document=visual.ReadManagedDocument(folder/"pack/pack.json",CatalogJsonKind::Pack);
    auto defs=std::make_shared<UBlockDefinitionStorage>();pf::Define(*defs,101);UBlockRegistry registry(nullptr,defs);pf::Write(folder/"prefab/item.json",pf::RichObject(0));auto library=std::make_shared<UObjectLibrary>();library->LoadMerged(folder/"prefab",{},registry);
    CatalogSourcedInputProfiles six;six.Add(CatalogInputFamily::PackRegistry,ReadPackRegistryInputFamily(UWorldGenPack::GetInputSourceSnapshot()));six.Add(CatalogInputFamily::FeaturesRefs,ReadFeaturesRefsInputFamily(UObjectFeatureConfigStorage::GetInputSourceSnapshot(),UWorldGenRefs::GetInputSourceSnapshot()));six.Add(CatalogInputFamily::BlockMerge,ReadBlockMergeInputFamily(merge.root));six.Add(CatalogInputFamily::PrefabLibrary,ReadPrefabLibraryInputFamily(library));six.Add(CatalogInputFamily::WorldInputs,current);six.Add(CatalogInputFamily::ManagedFiles,ReadManagedFilesInputFamily(document,CatalogJsonKind::Pack));
    CatalogOwnerProfileBinding legacy;for(size_t i=0;i<static_cast<size_t>(CatalogOwnerRow::Count);++i)legacy.Cover(static_cast<CatalogOwnerRow>(i));for(size_t i=0;i<9;++i)legacy.Supply(static_cast<CatalogInputFamily>(i),current.Current());legacy.runtime_history_known=true;
    const auto counts=BoundCatalogOwnerSource(catalog_composition_fixture::OwnerCountProfile());const auto partial=BindSourcedCatalogOwnerProfiles(counts,legacy,six,current.Current(),0);
    check("W25",six.CurrentFamilies()==63&&!partial.supported&&!partial.requested_heap_upper);report["binding"]={{"actual_mask",six.CurrentFamilies()},{"all",511},{"supported",partial.supported},{"upper",partial.requested_heap_upper}};
    bool noRequests=false;size_t requests{};{observation::Scope epoch(0);auto capturedSource=ReadWorldInputsInputFamily(next);CatalogSourcedInputProfiles frame;const auto a=frame.Add(CatalogInputFamily::WorldInputs,capturedSource),b=frame.Add(CatalogInputFamily::WorldInputs,capturedSource);const auto now=capturedSource.Current();const auto refused=BindSourcedCatalogOwnerProfiles(counts,legacy,frame,now,0);requests=observation::Snapshot().attempts;noRequests=now.supported&&a==CatalogSourcedInputProfiles::Result::Added&&b==CatalogSourcedInputProfiles::Result::Alias&&!refused.supported&&!requests&&!observation::Snapshot().refusals;}
    check("W23",noRequests&&!observation::Snapshot().live&&!observation::Snapshot().blocks);report["metadata_requests"]=requests;report["layout"]={{"profile",sizeof(CatalogInputVersionSource)},{"frame",sizeof(CatalogSourcedInputProfiles)},{"state",sizeof(WorldGenInputState)}};merge.Retire();
  }catch(const std::exception &e){++failures;report["exception"]=e.what();}
  report["status"]=failures?"FAIL":"PASS_SCOPED_WORLD_INPUTS_TYPED_SOURCE";report["failures"]=failures;if(captured)*captured=report;std::ofstream file(output);file<<report.dump(2)<<'\n';return !file?2:failures?1:0;
}
inline int RunFull(const char *reportPath,WorldCaseRunner worldCase)
{
  const std::filesystem::path output(reportPath);if(std::filesystem::exists(output))return 2;Json report={{"schema","world-inputs-full-source.v1"},{"cases",Json::array()}};size_t failures=0;
  const auto child=[&](const char *suffix){return output.parent_path()/(output.stem().string()+suffix+".json");};
  Json boundary,one,two,typed,world;const auto boundaryFile=child("-boundary");const int boundaryCode=RunBoundary(boundaryFile.string().c_str(),&boundary);report["boundary"]=boundary;
  if(boundaryCode){report["status"]="FAIL_BOUNDARY";report["failures"]=1;report["remaining25"]="NOT_RUN_BOUNDARY_FAILURE";std::ofstream file(output);file<<report.dump(2)<<'\n';return 1;}
  const auto oneFile=child("-WI1"),twoFile=child("-WI2"),typedFile=child("-typed"),worldFile=child("-world");
  const bool first=Run(oneFile.string().c_str(),"WI1",&one)==0,second=RunResolved(twoFile.string().c_str(),&two)==0,third=RunTyped(typedFile.string().c_str(),&typed)==0;
  const bool liveWorld=worldCase&&worldCase(worldFile.string().c_str(),&world)==0;
  const auto phaseCase=[&](size_t n){return first&&one["cases"][n-1]["status"]=="PASS_SCOPED_WI1";};
  const auto otherCase=[&](const Json &rows,const std::string &id){for(const auto &row:rows)if(row["id"]==id)return row["pass"].get<bool>();return false;};
  for(size_t n=1;n<=28;++n){char id[8];std::snprintf(id,sizeof(id),"W%02zu",n);bool good=phaseCase(n);
    if(n>=13&&n<=16)good=second&&otherCase(two["cases"],id);
    if(n==19||n==20||n==22||n==23||n==25)good=third&&otherCase(typed["cases"],id);
    if(n==21)good=first&&second&&one["cases"][20]["status"]=="PARTIAL_WI1_4_OF_5_ROUTES_RESOLVER_PENDING"&&otherCase(two["cases"],"W21_RESOLVER");
    if(n==26)good=second&&otherCase(two["cases"],id);
    if(n==27)good=liveWorld;
    if(n==28)good=boundaryCode==0;
    const bool pending=n==27&&!worldCase;if(!good&&!pending)++failures;
    report["cases"].push_back({{"id",id},{"status",pending?"PENDING_SAME_SOURCE_ACTUAL_WORLD":good?"PASS":"FAIL"}});
  }
  report["phase_reports"]={{"WI1",one},{"WI2",two},{"typed",typed},{"world",world}};
  report["status"]=failures?"FAIL":liveWorld?"PASS_SCOPED_WORLD_INPUTS_FULL28_SOURCE":"PASS_SCOPED_WORLD_INPUTS_CPU27_PENDING_WORLD";report["failures"]=failures;report["full28_pass"]=!failures&&liveWorld;report["family_qualified"]=false;report["negative_old_emission_control_required"]=true;report["canonical_required"]=true;
  std::ofstream file(output);file<<report.dump(2)<<'\n';return !file?2:failures?1:0;
}

} // namespace cutum::world_inputs_source_fixture
