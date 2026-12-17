#pragma once
#include "WorldGen/Core/WorldGenSets.h"
#include "Core/Memory/StlSourceStorage.h"
#include <array>

namespace cutum
{
inline void AddWorldInputSource(NameStorageEnvelope &out,const NameStorageEnvelope &part) noexcept
{
  out.supported=out.supported&&part.supported;out.overflow=out.overflow||part.overflow;
  NameStorageAdd(out,part.requested);
}
inline void SubtractWorldInputSource(NameStorageEnvelope &out,const NameStorageEnvelope &part) noexcept
{
  out.supported=out.supported&&part.supported;out.overflow=out.overflow||part.overflow;
  if(part.requested>out.requested){out.requested=0;out.supported=false;}
  else out.requested-=part.requested;
}
inline void AdvanceWorldInputRevision(uint64_t &revision,NameStorageEnvelope &source) noexcept
{
  if(revision==UINT64_MAX){source.supported=false;source.overflow=true;}
  else ++revision;
}
template<class Rule> inline NameStorageEnvelope WorldInputProfileText(const Rule &entry) noexcept
{
  StlSourceStorage s;s.Text(entry.Tree.TrunkBlock);s.Text(entry.Tree.LeavesBlock);
  s.Text(entry.Shrub.StemBlock);s.Text(entry.Shrub.LeavesBlock);s.Text(entry.Shrub.AccentBlock);return s.bytes;
}
// Stack operation ledgers: child text is fed at actual successful writes.
// Finish reads fixed fields and destination shapes,never a completed graph.
struct WorldGenEntryRetainedSource
{
  NameStorageEnvelope text{0,StlSourceStorage::SupportedProfile(),false};size_t keys{};
  void Key(const std::string &key) noexcept
  {StlSourceStorage s;s.Text(key);AddWorldInputSource(text,s.bytes);++keys;}
  NameStorageEnvelope Finish(const WorldGenObjectEntry &entry) const noexcept
  {
    StlSourceStorage s;s.Text(entry.ObjectName);s.Text(entry.Scatter.BlockName);
    AddWorldInputSource(s.bytes,WorldInputProfileText(entry));
    s.VectorBacking(entry.Biomes);s.VectorBacking(entry.SubBiomes);AddWorldInputSource(s.bytes,text);
    s.bytes.supported=s.bytes.supported&&keys==entry.Biomes.size()+entry.SubBiomes.size();return s.bytes;
  }
};
struct WorldGenSectionRetainedSource
{
  NameStorageEnvelope children{0,StlSourceStorage::SupportedProfile(),false};size_t entries{};
  void Entry(const NameStorageEnvelope &body) noexcept {AddWorldInputSource(children,body);++entries;}
  NameStorageEnvelope Finish(const WorldGenObjectSection &section) const noexcept
  {
    StlSourceStorage s;s.VectorBacking(section.Entries);AddWorldInputSource(s.bytes,children);
    s.bytes.supported=s.bytes.supported&&entries==section.Entries.size();return s.bytes;
  }
};
struct WorldGenSetsRetainedSource
{
  NameStorageEnvelope children{0,StlSourceStorage::SupportedProfile(),false};
  std::array<size_t,6> rows{};
  void Row(size_t pool,const std::string &key,const NameStorageEnvelope &body) noexcept
  {
    if(pool>=rows.size()){children.supported=false;return;}
    StlSourceStorage s;s.Text(key);AddWorldInputSource(s.bytes,body);AddWorldInputSource(children,s.bytes);++rows[pool];
  }
  NameStorageEnvelope Finish(const WorldGenSets &sets) const noexcept
  {
    StlSourceStorage s;s.Hash(sets.VegetationSections);s.Hash(sets.GroundCoverSections);
    s.Hash(sets.DecorationSections);s.Hash(sets.StructureSections);s.Hash(sets.Terrain);s.Hash(sets.Ores);
    AddWorldInputSource(s.bytes,children);
    s.bytes.supported=s.bytes.supported&&rows==std::array<size_t,6>{sets.VegetationSections.size(),sets.GroundCoverSections.size(),
      sets.DecorationSections.size(),sets.StructureSections.size(),sets.Terrain.size(),sets.Ores.size()};return s.bytes;
  }
};
struct WorldGenResolvedRuleSource
{
  NameStorageEnvelope text{0,StlSourceStorage::SupportedProfile(),false};size_t keys{};
  void Key(const std::string &key) noexcept
  {StlSourceStorage s;s.Text(key);AddWorldInputSource(text,s.bytes);++keys;}
  NameStorageEnvelope Finish(const ObjectFeatureRule &rule) const noexcept
  {
    StlSourceStorage s;s.Text(rule.ObjectName);s.Text(rule.Scatter.BlockName);
    AddWorldInputSource(s.bytes,WorldInputProfileText(rule));s.VectorBacking(rule.Biomes);
    s.VectorBacking(rule.BiomeKeys);s.VectorBacking(rule.SubBiomes);AddWorldInputSource(s.bytes,text);
    s.bytes.supported=s.bytes.supported&&keys==rule.BiomeKeys.size();return s.bytes;
  }
};
struct WorldGenResolvedRetainedSource
{
  NameStorageEnvelope children{0,StlSourceStorage::SupportedProfile(),false};size_t rules{},caves{};
  void Rule(const NameStorageEnvelope &body) noexcept {AddWorldInputSource(children,body);++rules;}
  void Cave(const CaveFeatureRule &rule) noexcept
  {StlSourceStorage s;s.Text(rule.BiomeKeyName);s.Text(rule.BlockName);AddWorldInputSource(children,s.bytes);++caves;}
  NameStorageEnvelope Finish(const ObjectFeatureConfig &resolved) const noexcept
  {
    StlSourceStorage s;s.VectorBacking(resolved.Vegetation);s.VectorBacking(resolved.GroundCover);
    s.VectorBacking(resolved.Decoration);s.VectorBacking(resolved.Structures);s.VectorBacking(resolved.CaveFeatures);
    AddWorldInputSource(s.bytes,children);s.bytes.supported=s.bytes.supported&&
      rules==resolved.Vegetation.size()+resolved.GroundCover.size()+resolved.Decoration.size()+resolved.Structures.size()&&caves==resolved.CaveFeatures.size();return s.bytes;
  }
};
} // namespace cutum
