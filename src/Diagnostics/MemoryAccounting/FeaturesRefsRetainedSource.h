#pragma once
#include "Core/Memory/StlSourceStorage.h"
#include "WorldGen/Features/ObjectFeatureConfig.h"
#include "WorldGen/Core/WorldGenRefs.h"
#include <type_traits>
namespace cutum
{
// Fresh typed temporary children are declared before adoption. Only the
// known destination vector/hash shapes are read after successful construction.
struct FeatureRulesInputSource
{
  NameStorageEnvelope children{0,StlSourceStorage::SupportedProfile(),false};
  size_t rules{},caves{};
  void Add(const NameStorageEnvelope &value) noexcept
  {children.supported=children.supported&&value.supported;children.overflow=children.overflow||value.overflow;NameStorageAdd(children,value.requested);}
  void BeforeRule(const ObjectFeatureRule &r) noexcept
  {
    static_assert(std::is_nothrow_move_constructible_v<ObjectFeatureRule>);
    StlSourceStorage s;s.Text(r.ObjectName);s.Text(r.Scatter.BlockName);s.Text(r.Tree.TrunkBlock);s.Text(r.Tree.LeavesBlock);
    s.Text(r.Shrub.StemBlock);s.Text(r.Shrub.LeavesBlock);s.Text(r.Shrub.AccentBlock);
    s.VectorBacking(r.Biomes);s.VectorBacking(r.BiomeKeys);s.VectorBacking(r.SubBiomes);for(const auto &key:r.BiomeKeys)s.Text(key);
    Add(s.bytes);++rules;
  }
  void BeforeCave(const CaveFeatureRule &r) noexcept
  {
    static_assert(std::is_nothrow_move_constructible_v<CaveFeatureRule>);
    StlSourceStorage s;s.Text(r.BiomeKeyName);s.Text(r.BlockName);Add(s.bytes);++caves;
  }
  NameStorageEnvelope Finish(const ObjectFeatureConfig &root) const noexcept
  {
    StlSourceStorage s;s.VectorBacking(root.Vegetation);s.VectorBacking(root.GroundCover);s.VectorBacking(root.Decoration);s.VectorBacking(root.Structures);s.VectorBacking(root.CaveFeatures);
    s.bytes.supported=s.bytes.supported&&children.supported&&rules==root.Vegetation.size()+root.GroundCover.size()+root.Decoration.size()+root.Structures.size()&&caves==root.CaveFeatures.size();
    s.bytes.overflow=s.bytes.overflow||children.overflow;NameStorageAdd(s.bytes,children.requested);return s.bytes;
  }
};
struct RefsInputSource
{
  NameStorageEnvelope children{0,StlSourceStorage::SupportedProfile(),false};size_t rows{};
  void BeforeRow(const std::string &key,const WorldGenSlotSpec &slot) noexcept
  {
    StlSourceStorage s;s.VectorBacking(slot.BlockNames);for(const auto &name:slot.BlockNames)s.Text(name);s.Text(slot.FallbackSlot);
    NameStorageSourceLayout layout;layout.string_sso=15;layout.string_max=key.max_size();
    NameStorageAdd(s.bytes,NameStorageStringGrowth(15,key.size(),layout,s.bytes));
    children.supported=children.supported&&s.bytes.supported;children.overflow=children.overflow||s.bytes.overflow;NameStorageAdd(children,s.bytes.requested);++rows;
  }
  NameStorageEnvelope Finish(const WorldGenRefsCatalog &root) const noexcept
  {
    StlSourceStorage s;s.Hash(root);s.bytes.supported=s.bytes.supported&&children.supported&&rows==root.size();s.bytes.overflow=s.bytes.overflow||children.overflow;
    NameStorageAdd(s.bytes,children.requested);return s.bytes;
  }
};
} // namespace cutum
