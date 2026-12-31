#pragma once
#include "Test/TerrainCreationSourceFixture.h"
#include "World/Objects/ObjectUtil.h"
#include "World/Physics/FallingBlockRules.h"
#include "World/Physics/FluidFillPolicy.h"
#include "World/Physics/MaterialReactionRules.h"
#include <fstream>

namespace cutum
{
struct TerrainDirectProducerSourceProbe
{
  using Base=TerrainCreationSourceProbe;using Json=nlohmann::json;
  static void Require(bool okay,const char *why){Base::Require(okay,why);}
  static std::shared_ptr<UBlockDefinitionStorage> Definitions()
  {
    auto defs=std::make_shared<UBlockDefinitionStorage>();std::unordered_map<BlockId,BlockDefinition> rows;
    for(auto id:{8,9,10,11,13,14,42}){auto &d=rows[static_cast<BlockId>(id)];d.Physics=BlockPhysicsProfile::Solid();}
    rows[8].Name="stone";rows[9].Name="water";rows[10].Name="tall_grass";rows[11].Name="lava";
    rows[13].Name="grass";rows[14].Name="fire";rows[42].Name="sand";
    rows[9].Physics=BlockPhysicsProfile::FromPreset("water");rows[11].Physics=BlockPhysicsProfile::FromPreset("lava");
    rows[10].Physics.Movement.Occupancy=0.0f;rows[10].Render.Style=BlockRenderStyle::Cross;rows[10].Render.Transparent=true;
    rows[13].Physics.Flammable=true;rows[42].Physics.Falling=true;
    defs->ReplaceAll(std::move(rows),{{"stone",8},{"water",9},{"tall_grass",10},{"lava",11},{"grass",13},{"fire",14},{"sand",42}});return defs;
  }
  static const std::array<glm::ivec3,3> &Destinations()
  {static const std::array<glm::ivec3,3> p{glm::ivec3(-33,-19,-17),glm::ivec3(-2,-3,0),glm::ivec3(31,-35,49)};return p;}
  static bool Values(const UBlockWorld &world)
  {for(auto p:Destinations())if(world.GetBlock(p)!=8)return false;return true;}
  static Json Run(const std::filesystem::path &report_path)
  {
    Json report={{"schema","terrain-direct-producer-source-n13-ii.v1"},{"status","FAIL"},{"cases",Json::array()},
      {"N13_complete",false},{"whole_N_qualified",false}};
    const auto pass=[&](const char *id,Json detail){report["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
    try
    {
      auto defs=Definitions();UBlockRegistry registry(nullptr,defs);const glm::ivec3 anchor(-1,-17,-1);
      const auto root=std::filesystem::path(report_path.string()+".data-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
      Require(std::filesystem::create_directories(root),"fresh producer-only prefab folder");const auto file=root/"wide.json";
      const auto save=[&](bool wide){Json blocks=Json::array();if(wide){for(auto p:std::array<glm::ivec3,3>{glm::ivec3(-31,0,-17),glm::ivec3(0,16,0),glm::ivec3(33,-16,49)})blocks.push_back({{"dx",p.x},{"dy",p.y},{"dz",p.z},{"type","stone"}});}else blocks.push_back({{"dx",81},{"dy",0},{"dz",-65},{"type","stone"}});
        std::ofstream out(file);out<<Json{{"name","wide"},{"anchor",{1,2,-1}},{"blocks",blocks}}.dump();Require(bool(out),"write only new fixture prefab input");};
      save(true);UObjectLibrary library;library.Load(root.string(),registry);auto old=library.GetShared("wide");Require(old&&old->voxels.size()==3,"actual library immutable old signed prefab");
      UBlockWorld world;world.SetFluidDefinitions(defs.get());auto &m=world.GetChunkManager();size_t observed=0;bool prewrite=true;
      m.SetBeforeChunkAllocationFn([&]{++observed;const auto s=m.ReadTerrainCreationSource();prewrite&=s.ColumnsUpper()==observed&&m.GetResidentTerrainColumnCount()+1==observed&&m.IsTerrainCreationSourceCurrent(s);});
      const auto placed=PlaceObjectAt(world,registry,*old,anchor,false);m.SetBeforeChunkAllocationFn({});Base::Current(m,3);
      Require(placed.placedCount==3&&Values(world)&&prewrite&&observed==3,"actual signed prefab declarations visible before all three allocations");
      save(false);library.Load(root.string(),registry);auto next=library.GetShared("wide");Require(next&&next!=old&&next->voxels.size()==1&&old->voxels.size()==3,"real library replacement preserves immutable old definition");
      Require(PlaceObjectAt(world,registry,*next,anchor,false).placedCount==1&&world.GetBlock({79,-19,-65})==8&&Values(world),"new extent adds one actual destination without changing old data");Base::Current(m,4);
      PlaceObjectAt(world,registry,*old,anchor,false);Base::Current(m,4);const auto occupied=m.ReadTerrainCreationSource();
      Require(PlaceObjectAt(world,registry,*old,anchor,true).placedCount==0&&m.ReadTerrainCreationSource().Same(occupied),"actual skipOccupied is a no-op");
      pass("P1",{{"preallocation_observations",observed},{"preallocation_declarations_current",prewrite},{"old_new_voxels",{3,1}},{"actual_source",Base::View(m)},{"old_snapshot_retained",true}});

      UBlockWorld same,nominal,foreign,noop;size_t callback_calls=0;
      Require(PlaceObjectAt(same,registry,*old,anchor,false,{},[&](glm::ivec3 p,BlockId id){++callback_calls;same.SetBlock(p,id);}).placedCount==3&&Values(same),"real explicit same-world callback");Base::Current(same.GetChunkManager(),3);
      const auto caller_before=nominal.GetChunkManager().ReadTerrainCreationSource();
      PlaceObjectAt(nominal,registry,*old,anchor,false,{},[&](glm::ivec3 p,BlockId id){++callback_calls;foreign.SetBlock(p,id);});
      const auto foreign_source=foreign.GetChunkManager().ReadTerrainCreationSource();
      Require(Values(foreign)&&nominal.GetChunkManager().ReadTerrainCreationSource().Same(caller_before)&&
        !nominal.GetChunkManager().IsTerrainCreationSourceCurrent(foreign_source)&&!nominal.GetChunkManager().GetResidentTerrainColumnCount(),"foreign callback binds only its real destination,not nominal caller");Base::Current(foreign.GetChunkManager(),3);
      const auto ignored=PlaceObjectAt(noop,registry,*old,anchor,false,{},[&](glm::ivec3,BlockId){++callback_calls;});Base::Current(noop.GetChunkManager(),0);
      Require(ignored.placedCount==3&&callback_calls==9,"callback stats are not actual write/owner proof");
      pass("P2",{{"callback_calls",callback_calls},{"same_target_upper",3},{"foreign_target_upper",3},{"nominal_target_upper",0},{"noop_stats",ignored.placedCount},{"noop_actual_upper",0},{"foreign_source_rejected_at_nominal",true}});

      UBlockWorld removal;for(int y=1;y<=3;++y)removal.SetBlock({-17,y,33},10);removal.SetBlock({-17,4,33},8);
      const auto removal_before=removal.GetChunkManager().ReadTerrainCreationSource();const auto removed=BreakUnsupportedBlocksAbove(removal,registry,{-17,0,33},8);
      Require(removed==std::vector<glm::ivec3>{{-17,1,33},{-17,2,33},{-17,3,33}}&&removal.GetBlock({-17,4,33})==8&&
        removal.GetChunkManager().ReadTerrainCreationSource().declarations==removal_before.declarations&&!removal.GetChunkManager().IsTerrainCreationSourceCurrent(removal_before),"real unsupported decor removal preserves solid and invalidates old content source");Base::Current(removal.GetChunkManager(),1);
      pass("P3",{{"removed",removed.size()},{"solid_preserved",true},{"creation_upper",1},{"old_content_stale",true}});

      for(int cutoff=0;cutoff<3;++cutoff)
      {
        UBlockWorld partial;auto &pm=partial.GetChunkManager();int calls=0;bool refused=false;
        pm.SetBeforeChunkAllocationFn([&]{if(calls++==cutoff)throw std::bad_alloc{};});
        try{PlaceObjectAt(partial,registry,*old,anchor,false);}catch(const std::bad_alloc &){refused=true;}pm.SetBeforeChunkAllocationFn({});
        Require(refused&&pm.ReadTerrainCreationSource().ColumnsUpper()==uint64_t(cutoff+1)&&pm.GetResidentTerrainColumnCount()==size_t(cutoff),"actual partial prefab refusal retains admitted prefix and conservative declaration");
        for(int i=0;i<3;++i)Require(i<cutoff?partial.GetBlock(Destinations()[i])==8:partial.QueryBlock(Destinations()[i]).IsUnloaded(),"actual exact authored prefix retained");
        Require(PlaceObjectAt(partial,registry,*old,anchor,false).placedCount==3&&Values(partial),"actual prefab retry writes exact destinations");Base::Current(pm,4);
      }
      pass("P4",{{"actual_refusal_prefixes",3},{"retry_upper",4},{"actual_final_columns",3},{"all_authored_values_preserved",true}});

      Json falling=Json::array();bool all_falling_preserved=true;
      for(bool registry_overload:{false,true})
      {
        const auto fall=[&](UBlockWorld &w){return registry_overload?UFallingBlockRules::TryApplyFall(registry,w,{0,0,0},-64):UFallingBlockRules::TryApplyFall(*defs,w,{0,0,0},-64);};
        UBlockWorld ordinary;ordinary.SetBlock({0,0,0},42);auto &om=ordinary.GetChunkManager();bool before=false;
        om.SetBeforeChunkAllocationFn([&]{before=om.ReadTerrainCreationSource().ColumnsUpper()==2&&!om.HasChunk({0,-1,0});});
        Require(fall(ordinary),"actual falling rule crosses Y=0");om.SetBeforeChunkAllocationFn({});
        Require(before&&ordinary.GetBlock({0,0,0})==BLOCK_AIR&&ordinary.GetBlock({0,-1,0})==42,"real falling data and preallocation declaration");Base::Current(om,2);
        UBlockWorld denied;denied.SetBlock({0,0,0},42);auto &dm=denied.GetChunkManager();bool refused=false;
        dm.SetBeforeChunkAllocationFn([]{throw std::bad_alloc{};});try{fall(denied);}catch(const std::bad_alloc &){refused=true;}dm.SetBeforeChunkAllocationFn({});
        const auto old_id=denied.GetBlock({0,0,0});const bool preserved=refused&&old_id==42&&denied.QueryBlock({0,-1,0}).IsUnloaded()&&dm.ReadTerrainCreationSource().ColumnsUpper()==2;
        bool retried=false;if(preserved){retried=fall(denied);Base::Current(dm,3);Require(denied.GetBlock({0,0,0})==BLOCK_AIR&&denied.GetBlock({0,-1,0})==42,"real falling retry keeps exactly one relocated block");}
        all_falling_preserved&=preserved&&retried;const auto floor=om.ReadTerrainCreationSource();
        Require(!(registry_overload?UFallingBlockRules::TryApplyFall(registry,ordinary,{0,-1,0},-1):UFallingBlockRules::TryApplyFall(*defs,ordinary,{0,-1,0},-1))&&om.ReadTerrainCreationSource().Same(floor),"actual floor/no-op creates nothing");
        falling.push_back({{"registry_overload",registry_overload},{"ordinary_before_allocation",before},{"refused",refused},{"old_block_after_refusal",old_id},{"source_upper_after_refusal",2},{"preserved",preserved},{"retried",retried}});
      }
      report["falling_refusal_observations"]=falling;Require(all_falling_preserved,"actual falling allocation refusal must preserve original block in both overloads");
      pass("P5",{{"overloads",falling},{"ordinary_upper",2},{"retry_upper",3},{"floor_noop",true}});

      UBlockWorld fluid;fluid.SetFluidDefinitions(defs.get());auto &fm=fluid.GetChunkManager();const auto water=FluidCellState::Source().WithKind(FluidKind::Water);const glm::ivec3 ac(-7,-2,9),cell=ac*CHUNK_SIZE+glm::ivec3(1);
      UFluidFillPolicy::ApplyFluidFill(fluid,*defs,cell,9,water);Base::Current(fm,0);
      const auto air=Base::Air(registry,ac);Require(fm.InstallLoadedAirSlice(air,{{ac.x,0,ac.z},7},7,false),"actual decoded AIR fluid destination");
      UFluidFillPolicy::ApplyFluidFill(fluid,*defs,cell,9,water);Require(!fm.HasChunk(ac)&&fm.HasDecodedTerrainSlice(ac),"fluid fill refuses AIR-only geometry absence");Base::Current(fm,1);
      fluid.SetBlock(cell,10);Base::Current(fm,2);const auto before_fluid=fm.ReadTerrainCreationSource();
      UFluidFillPolicy::ApplyFluidFill(fluid,*defs,cell,9,water);Require(fluid.GetBlock(cell)==10&&fluid.GetFluidState(cell).GetKind()==FluidKind::Water&&fluid.GetFluidState(cell).Level==1&&!fluid.GetFluidState(cell).IsSource(),"actual decor fill preserves decor and stores flowing water");
      fluid.SetBlock(cell,8);Require(PackFluidCellState(fluid.GetFluidState(cell))==0,"solid clears stale fluid bytes");
      fluid.SetBlock(cell,9);Require(fluid.GetFluidState(cell).GetKind()==FluidKind::Water&&fluid.GetFluidState(cell).IsSource(),"liquid material creates actual source kind");
      fluid.SetBlock(cell,10);Require(fluid.GetFluidState(cell).GetKind()==FluidKind::Water,"permeable material preserves underlying fluid");
      fluid.SetBlock(cell,BLOCK_AIR);Require(PackFluidCellState(fluid.GetFluidState(cell))==0&&fm.HasDecodedTerrainSlice(ac)&&fm.ReadTerrainCreationSource().declarations==before_fluid.declarations&&!fm.IsTerrainCreationSourceCurrent(before_fluid),"actual AIR clears fluid,keeps decoded lineage and unchanged creation contribution");Base::Current(fm,2);
      pass("P6",{{"cold_fill_upper",0},{"decoded_air_fill_upper",1},{"materialized_upper",2},{"decor_kind_and_level",true},{"solid_and_air_clear_fluid",true},{"permeable_preserves_fluid",true},{"decoded_lineage_preserved",true}});

      UBlockWorld reaction;reaction.SetFluidDefinitions(defs.get());auto &rm=reaction.GetChunkManager();const glm::ivec3 wp(0,5,-1),lp(-1,5,0),contact(-1,5,-1),other(0,5,0);
      reaction.SetBlock(wp,9);reaction.SetBlock(lp,11);UMaterialReactionRules rules;const auto shadow=rm.ReadTerrainCreationSource();
      Require(rules.EvaluateNeighbors(reaction,registry,wp).empty()&&rm.ReadTerrainCreationSource().Same(shadow),"real shadow reaction is a no-op");rules.ShadowMode=false;
      Require(rules.EvaluateNeighbors(reaction,registry,wp).empty()&&reaction.QueryBlock(contact).IsUnloaded()&&reaction.QueryBlock(other).IsUnloaded()&&rm.ReadTerrainCreationSource().Same(shadow),"actual material rule rejects both cold contact cells");Base::Current(rm,2);
      const auto contact_coord=UChunkManager::WorldToChunk(contact);const auto contact_air=Base::Air(registry,contact_coord);Require(rm.InstallLoadedAirSlice(contact_air,{{contact_coord.x,0,contact_coord.z},7},7,false),"actual decoded AIR contact install");
      const auto reacted=rules.EvaluateNeighbors(reaction,registry,wp);Require(reacted.size()==1&&reacted.front().BlockPos==contact&&reaction.GetBlock(contact)==8&&reaction.QueryBlock(other).IsUnloaded()&&PackFluidCellState(reaction.GetFluidState(contact))==0&&rm.HasDecodedTerrainSlice(contact_coord),"real reaction materializes only decoded contact,clears fluid and preserves other unknown neighbor");Base::Current(rm,4);
      reaction.SetBlock({-5,6,-5},14);reaction.SetBlock({-4,6,-5},13);const auto before_fire=rm.ReadTerrainCreationSource();
      Require(!rules.EvaluateNeighbors(reaction,registry,{-4,6,-5}).empty()&&reaction.GetBlock({-4,6,-5})==14&&rm.ReadTerrainCreationSource().declarations==before_fire.declarations&&!rm.IsTerrainCreationSourceCurrent(before_fire),"actual fire conversion changes content without a new terrain owner");Base::Current(rm,4);
      pass("P7",{{"cold_contact_upper",2},{"decoded_contact_then_materialization_upper",4},{"reacted_contacts",reacted.size()},{"unknown_neighbor_preserved",true},{"fire_conversion",true},{"shadow_noop",true}});
      const auto query_attempts=Base::Queries(rm);Require(!query_attempts,"actual rule source queries allocate0");
      pass("P8",{{"query_count",8},{"query_attempts",query_attempts},{"strong_owners_preserved",true}});
      report["status"]="PASS_SCOPED_N13_E04_E05_PRODUCERS";
    }
    catch(const std::exception &error){report["exception"]=error.what();}
    return report;
  }
};
}
