#pragma once
#include "Test/TerrainCreatorGenerationContextFixture.h"
#include "World/Physics/FallingBlockRules.h"
namespace cutum
{
inline nlohmann::json RunTerrainCreatorPhysicsMinimum(const std::filesystem::path &,bool enforce=false)
{
  TerrainPublicEditContext context;context.Init();
  auto definitions=std::make_shared<UBlockDefinitionStorage>();BlockDefinition sand;sand.Name="sand";sand.Physics=BlockPhysicsProfile::Solid();sand.Physics.Falling=true;definitions->ReplaceAll({{42,sand}},{{"sand",42}});UBlockRegistry registry(nullptr,definitions);
  UBlockWorld world;const glm::ivec3 source(0,INT_MIN,0),opposite(0,INT_MAX,0);world.SetBlock(source,42);world.SetBlock(opposite,BLOCK_AIR);auto &manager=world.GetChunkManager();const auto before=manager.ReadTerrainCreationSource();
  TerrainCreatorGenerationContextProbe::Require(world.GetBlock(source)==42&&manager.HasChunk(UChunkManager::WorldToChunk(opposite))&&world.IsAir(opposite),"actual minimum source and opposite loaded AIR");
  const bool by_definition=UFallingBlockRules::CanFall(*definitions,world,source,INT_MIN),by_registry=UFallingBlockRules::CanFall(registry,world,source,INT_MIN);
  TerrainCreatorGenerationContextProbe::Require(manager.ReadTerrainCreationSource().Same(before)&&world.GetBlock(source)==42,"boundary predicate reads preserve real input/data/source");
  if(enforce)
  {
    world.SetVerticalProfile(WorldVerticalProfile{INT_MIN,INT_MIN+15});
    TerrainCreatorGenerationContextProbe::Require(!by_definition&&!by_registry&&!UFallingBlockRules::CanFall(*definitions,world,source)&&!UFallingBlockRules::CanFall(registry,world,source)&&!UFallingBlockRules::TryApplyFall(*definitions,world,source,INT_MIN)&&!UFallingBlockRules::TryApplyFall(registry,world,source,INT_MIN)&&!UFallingBlockRules::TryApplyFall(*definitions,world,source)&&!UFallingBlockRules::TryApplyFall(registry,world,source),"all explicit/default lower-bound APIs reject before coordinate subtraction");
    TerrainCreatorGenerationContextProbe::Require(manager.ReadTerrainCreationSource().Same(before)&&world.GetBlock(source)==42&&world.GetBlock(opposite)==BLOCK_AIR,"guarded minimum source/opposite data and receipt unchanged");
  }
  return {{"status",enforce?"PASS_MINIMUM_FALLING_COORDINATE_GUARD":"OBSERVED_MINIMUM_FALLING_PREDICATES_BEFORE_COORDINATE_GUARD"},{"definition_can_fall",by_definition},{"registry_can_fall",by_registry},{"minimum_source_retained",true},{"opposite_loaded_AIR",true},{"source_unchanged",true},{"C07_complete",false}};
}
}
