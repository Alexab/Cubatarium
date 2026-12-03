#pragma once
#include "WorldGen/Core/WorldGenPack.h"
#include "Core/Memory/StlSourceStorage.h"
namespace cutum
{
inline void AddPackSource(NameStorageEnvelope &out,const NameStorageEnvelope &part) noexcept
{out.supported=out.supported&&part.supported;out.overflow=out.overflow||part.overflow;NameStorageAdd(out,part.requested);}
inline NameStorageEnvelope PackSourceText(const std::string &value) noexcept
{StlSourceStorage s;s.Text(value);return s.bytes;}
struct BiomeCatalogRetainedSource
{
  NameStorageEnvelope children{0,StlSourceStorage::SupportedProfile(),false};size_t weights{},subs{};
  void WeightKey(const std::string &key) noexcept {AddPackSource(children,PackSourceText(key));++weights;}
  void SubKey(const std::string &key) noexcept {AddPackSource(children,PackSourceText(key));++subs;}
  void ReplaceSubSlot(const NameStorageEnvelope &before,const std::string &after) noexcept
  {
    children.supported=children.supported&&before.supported;children.overflow=children.overflow||before.overflow;
    if(before.requested>children.requested){children.supported=false;children.requested=0;}else children.requested-=before.requested;
    AddPackSource(children,PackSourceText(after));
  }
  NameStorageEnvelope Finish(const BiomePackDefinition &root) const noexcept
  {
    StlSourceStorage s;s.Text(root.SurfaceSlot);s.Text(root.SubsurfaceSlot);s.Text(root.SurfaceSlotV3);s.Text(root.SubsurfaceSlotV3);
    s.Hash(root.FeatureWeights);s.Hash(root.SubBiomes);AddPackSource(s.bytes,children);
    s.bytes.supported=s.bytes.supported&&weights==root.FeatureWeights.size()&&subs==root.SubBiomes.size();return s.bytes;
  }
};
// Stack scalars fed by actual successful child writes/adoptions. Final shapes
// are O(1);there is no traversal of the completed root or allocation history.
struct PackRegistryRetainedSource
{
  NameStorageEnvelope children{0,StlSourceStorage::SupportedProfile(),false};size_t biomes{},ores{};
  void Biome(const std::string &key,const NameStorageEnvelope &body) noexcept
  {AddPackSource(children,PackSourceText(key));AddPackSource(children,body);++biomes;}
  void Ore(const PackOreRule &rule) noexcept {AddPackSource(children,PackSourceText(rule.Slot));++ores;}
  NameStorageEnvelope Finish(const WorldGenPack &root,const NameStorageEnvelope &registry) const noexcept
  {
    StlSourceStorage s;s.Text(root.Id);s.Text(root.BiomeMapImagePath);s.Text(root.Ravines.FeatherMode);
    s.VectorBacking(root.Pipeline.StageOrder);s.VectorBacking(root.Ores.Rules);s.VectorBacking(root.SurfaceClimateBiomes);s.VectorBacking(root.CaveClimateBiomes);s.Hash(root.Biomes);
    AddPackSource(s.bytes,children);AddPackSource(s.bytes,registry);
    s.bytes.supported=s.bytes.supported&&biomes==root.Biomes.size()&&ores==root.Ores.Rules.size();return s.bytes;
  }
};
} // namespace cutum
