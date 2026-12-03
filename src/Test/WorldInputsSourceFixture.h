#pragma once
#include "WorldGen/Core/WorldGenInputState.h"
#include "WorldGen/Core/SourceInputStorageCensus.h"
#include "WorldGen/Core/WorldGenContentPin.h"
#include <optional>
#include <fstream>
namespace cutum::world_inputs_source_fixture
{
using Json=nlohmann::json;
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
inline int Run(const char *reportPath,const char *phase)
{
  if(!reportPath||!phase||std::string(phase)!="WI1")return 2;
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
  std::ofstream out(output);out<<report.dump(2)<<'\n';if(!out)return 2;std::cout<<report.dump()<<'\n';return failures?1:0;
}
} // namespace cutum::world_inputs_source_fixture
