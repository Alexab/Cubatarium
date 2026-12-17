#include "Blocks/BlockRegistry.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Render/Textures/TextureCube.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "World/Physics/FluidPermeabilityUtil.h"
#include "World/Physics/MaterialReactionRulesRegistry.h"
#include <algorithm>

namespace cutum
{

namespace
{

const BlockDefinition *
FindDefinition(const std::shared_ptr<const BlockDefinitionCatalog> &catalog,
               BlockId id)
{
  if (!catalog)
  {
    return nullptr;
  }
  const auto it = catalog->ById.find(id);
  if (it != catalog->ById.end())
  {
    return &it->second;
  }
  return nullptr;
}

} // namespace

UBlockRegistry::UBlockRegistry(
    std::shared_ptr<UTextureCubeStorage> textures,
    std::shared_ptr<UBlockDefinitionStorage> definitions)
    : Textures(std::move(textures)), Definitions(std::move(definitions)),
      SolidDefault(BlockPhysicsProfile::Solid())
{
  RebuildMaps();
}

void UBlockRegistry::SetMergeRegistry(
    std::shared_ptr<UBlockMergeRegistry> merge_registry)
{
  MergeRegistry = std::move(merge_registry);
  RebuildMaps();
}

void UBlockRegistry::SetDefinitions(
    std::shared_ptr<UBlockDefinitionStorage> definitions)
{
  std::unique_lock lock(MapsMutex);
  Definitions = std::move(definitions);
  if (Maps.revision) ++Maps.revision;
}

void UBlockRegistry::Reload() { RebuildMaps(); }

void UBlockRegistry::RebuildMaps()
{
  std::unique_lock lock(MapsMutex);
  // An interrupted rebuild leaves no usable declaration until a full retry.
  if (Maps.revision) ++Maps.revision;
  Maps.identity=0;
  NameToId.clear();
  IdToName.clear();
  StlSourceStorage strings;
  const auto install=[&](const std::string &name,BlockId id) {
    const auto inserted=NameToId.insert_or_assign(name,id);
    if (inserted.second) strings.Text(inserted.first->first);
    auto &reverse=IdToName[id];
    StlSourceStorage prior;
    prior.Text(reverse);
    if (prior.bytes.overflow || prior.bytes.requested>strings.bytes.requested)
      strings.bytes.supported=false;
    else strings.bytes.requested-=prior.bytes.requested;
    reverse=name;
    strings.Text(reverse);
  };
  const auto finish=[&] {
    StlSourceStorage tables,token;
    tables.Hash(NameToId);
    tables.Hash(IdToName);
    token.SharedObject<const unsigned char>();
    if (!strings.bytes.supported || strings.bytes.overflow || !tables.bytes.supported ||
        tables.bytes.overflow || !token.bytes.supported || token.bytes.overflow) return;
    Maps={Maps.revision,reinterpret_cast<uintptr_t>(LifetimeIdentity.get()),
          tables.bytes.requested,strings.bytes.requested,token.bytes.requested};
  };
#ifndef CUTUM_PHYSICS_LIGHT_REGISTRY
  if (MergeRegistry)
  {
    const auto name_to_id = MergeRegistry->SnapshotNameToId();
    for (const auto &entry : name_to_id)
    {
      install(entry.first,entry.second);
    }
    return finish();
  }
#endif
  if (Definitions)
  {
    const auto catalog = Definitions->GetCatalogSnapshot();
    for (const auto &entry : catalog->ById)
    {
      install(entry.second.Name,entry.first);
    }
  }
#ifndef CUTUM_PHYSICS_LIGHT_REGISTRY
  if (!Textures)
  {
    return finish();
  }
  for (const auto &entry : Textures->GetTextures())
  {
    const auto &cube = entry.second;
    const BlockId Id = static_cast<BlockId>(cube.GetTypeId());
    if (Id == BLOCK_AIR)
    {
      continue;
    }
    install(cube.GetName(),Id);
  }
#endif
  finish();
}

std::shared_ptr<const BlockDefinitionCatalog>
UBlockRegistry::GetDefinitionsCatalogSnapshot() const
{
  return Definitions ? Definitions->GetCatalogSnapshot() : nullptr;
}

BlockId UBlockRegistry::GetPackBlockIdByTypeName(const std::string &Name) const
{
#ifndef CUTUM_PHYSICS_LIGHT_REGISTRY
  if (MergeRegistry)
  {
    return MergeRegistry->LookupBlockName(Name);
  }
#endif
  if (Definitions)
  {
    const auto catalog = Definitions->GetCatalogSnapshot();
    const auto name_it = catalog->NameToId.find(Name);
    if (name_it != catalog->NameToId.end())
    {
      return name_it->second;
    }
  }
  {
    std::shared_lock lock(MapsMutex);
    const auto it = NameToId.find(Name);
    if (it != NameToId.end())
    {
      return it->second;
    }
  }
#ifndef CUTUM_PHYSICS_LIGHT_REGISTRY
  if (Textures)
  {
    const size_t Id = Textures->GetTypeIdByName(Name);
    if (Id != 0)
    {
      return static_cast<BlockId>(Id);
    }
  }
#endif
  return BLOCK_AIR;
}

BlockId UBlockRegistry::GetIdByTypeName(const std::string &Name) const
{
#ifndef CUTUM_PHYSICS_LIGHT_REGISTRY
  if (MergeRegistry)
  {
    return MergeRegistry->ResolveName(Name);
  }
#endif
  if (Definitions)
  {
    const auto catalog = Definitions->GetCatalogSnapshot();
    const auto name_it = catalog->NameToId.find(Name);
    if (name_it != catalog->NameToId.end())
    {
      return name_it->second;
    }
  }
  {
    std::shared_lock lock(MapsMutex);
    const auto it = NameToId.find(Name);
    if (it != NameToId.end())
    {
      return it->second;
    }
  }
#ifndef CUTUM_PHYSICS_LIGHT_REGISTRY
  if (Textures)
  {
    const size_t Id = Textures->GetTypeIdByName(Name);
    if (Id != 0)
    {
      return static_cast<BlockId>(Id);
    }
  }
#endif
  return BLOCK_AIR;
}

namespace
{
using RegistryName=CatalogNameBuffer::Local<CatalogNameBuffer::Source::Registry>;
RegistryName &CallingRegistryName() noexcept {thread_local RegistryName name;return name;}
}

std::string &UBlockRegistry::ThreadNameKeep()
{return CallingRegistryName().Value();}

const std::string &UBlockRegistry::GetThreadNameForCensus()
{return ThreadNameKeep();}

RuntimeTextInputSourceSnapshot UBlockRegistry::GetCallingThreadNameInputSourceSnapshot() noexcept
{
  static std::atomic<uint64_t> clock{0};
  static thread_local const uint64_t incarnation=IssueRuntimeTextThreadIncarnation(clock);
  const auto &name=ThreadNameKeep();auto out=ReadRuntimeLabelInputSource(name);
  // The actual merge lookup first copies into its own calling-thread string,
  // then the registry copies that value. Both backings survive the query.
  const auto merge=UBlockMergeRegistry::GetCallingThreadNameInputSourceSnapshot();
  out.requests[0]=merge.payload.requested;NameStorageAdd(out.payload,merge.payload.requested);
  out.payload.supported=out.payload.supported&&merge.payload.supported;
  out.payload.overflow=out.payload.overflow||merge.payload.overflow;
  out.identity=reinterpret_cast<uintptr_t>(&name);out.incarnation=incarnation;
  out.payload.supported=out.payload.supported&&incarnation!=0;return out;
}

void UBlockRegistry::ReleaseThreadName() noexcept
{CallingRegistryName().Clear();}

const std::string &UBlockRegistry::GetTypeNameById(BlockId Id) const
{
  static const std::string empty;
  auto &cached_name=CallingRegistryName();
#ifndef CUTUM_PHYSICS_LIGHT_REGISTRY
  if (MergeRegistry)
  {
    if (const std::string *name = MergeRegistry->GetTypeNameById(Id))
    {
      return cached_name.Assign(*name);
    }
  }
#endif
  if (Definitions)
  {
    const auto catalog = Definitions->GetCatalogSnapshot();
    if (const BlockDefinition *def = FindDefinition(catalog, Id))
    {
      return cached_name.Assign(def->Name);
    }
  }
  {
    std::shared_lock lock(MapsMutex);
    const auto it = IdToName.find(Id);
    if (it != IdToName.end())
    {
      return it->second;
    }
  }
#ifndef CUTUM_PHYSICS_LIGHT_REGISTRY
  if (Textures)
  {
    const auto texIt = Textures->GetTextures().find(static_cast<size_t>(Id));
    if (texIt != Textures->GetTextures().end())
    {
      return texIt->second.GetName();
    }
  }
#endif
  return empty;
}

const BlockPhysicsProfile &UBlockRegistry::Physics(BlockId Id) const
{
  if (Id == BLOCK_AIR)
  {
    return SolidDefault;
  }
  if (Definitions)
  {
    const auto catalog = Definitions->GetCatalogSnapshot();
    if (const BlockDefinition *def = FindDefinition(catalog, Id))
    {
      thread_local BlockPhysicsProfile cached_physics;
      cached_physics = def->Physics;
      return cached_physics;
    }
  }
  return SolidDefault;
}

bool UBlockRegistry::BlocksMovement(BlockId Id) const
{
  if (Id == BLOCK_AIR)
  {
    return false;
  }
  return Physics(Id).Movement.Occupancy >= 1.0f;
}

bool UBlockRegistry::IsSolid(BlockId Id) const { return BlocksMovement(Id); }

bool UBlockRegistry::IsFallingBlock(BlockId Id) const
{
  if (Definitions)
  {
    const auto catalog = Definitions->GetCatalogSnapshot();
    if (const BlockDefinition *def = FindDefinition(catalog, Id))
    {
      return def->Physics.Falling;
    }
  }
  return false;
}

bool UBlockRegistry::IsLiquid(BlockId Id) const
{
  if (Definitions)
  {
    const auto catalog = Definitions->GetCatalogSnapshot();
    if (const BlockDefinition *def = FindDefinition(catalog, Id))
    {
      return def->Physics.IsLiquid;
    }
  }
  return false;
}

bool UBlockRegistry::IsFloodable(BlockId Id) const
{
  if (Definitions)
  {
    const auto catalog = Definitions->GetCatalogSnapshot();
    if (const BlockDefinition *def = FindDefinition(catalog, Id))
    {
      return def->Physics.Floodable;
    }
  }
  return false;
}

bool UBlockRegistry::IsFluidPermeable(BlockId Id) const
{
  if (Definitions)
  {
    const auto catalog = Definitions->GetCatalogSnapshot();
    const BlockDefinition *def = FindDefinition(catalog, Id);
    return IsFluidPermeableFromDefinition(
        Id, def, def != nullptr && def->Physics.IsLiquid);
  }
  return false;
}

bool UBlockRegistry::IsFlammable(BlockId Id) const
{
  if (Definitions)
  {
    const auto catalog = Definitions->GetCatalogSnapshot();
    if (const BlockDefinition *def = FindDefinition(catalog, Id))
    {
      return def->Physics.Flammable;
    }
  }
  return false;
}

bool UBlockRegistry::IsFireBlock(BlockId Id) const
{
  if (Id == BLOCK_AIR)
  {
    return false;
  }
  return GetTypeNameById(Id) == MaterialReactionRegistry::FireTypeName();
}

float UBlockRegistry::GetLiquidViscosity(BlockId Id) const
{
  if (Definitions)
  {
    const auto catalog = Definitions->GetCatalogSnapshot();
    if (const BlockDefinition *def = FindDefinition(catalog, Id))
    {
      return std::max(1.0f, def->Physics.LiquidViscosity);
    }
  }
  return 1.0f;
}

bool UBlockRegistry::IsTransparent(BlockId Id) const
{
  if (Id == BLOCK_AIR)
  {
    return true;
  }
  if (Definitions)
  {
    const auto catalog = Definitions->GetCatalogSnapshot();
    if (const BlockDefinition *def = FindDefinition(catalog, Id))
    {
      return def->Render.Transparent;
    }
  }
  return false;
}

BlockRenderStyle UBlockRegistry::GetRenderStyle(BlockId Id) const
{
  if (Definitions)
  {
    const auto catalog = Definitions->GetCatalogSnapshot();
    if (const BlockDefinition *def = FindDefinition(catalog, Id))
    {
      return def->Render.Style;
    }
  }
  return BlockRenderStyle::UCube;
}

const FluidViewProfile *UBlockRegistry::GetFluidView(BlockId Id) const
{
  if (Definitions)
  {
    const auto catalog = Definitions->GetCatalogSnapshot();
    if (const BlockDefinition *def = FindDefinition(catalog, Id))
    {
      if (def->Render.Style == BlockRenderStyle::Fluid ||
          def->Render.Style == BlockRenderStyle::Cross ||
          def->Render.FluidView.OverlayAlpha > 0.0f)
      {
        thread_local FluidViewProfile cached_view;
        cached_view = def->Render.FluidView;
        return &cached_view;
      }
    }
  }
  return nullptr;
}

const BlockAnimationSpec &UBlockRegistry::Animation(BlockId Id) const
{
  if (Definitions)
  {
    const auto catalog = Definitions->GetCatalogSnapshot();
    if (const BlockDefinition *def = FindDefinition(catalog, Id))
    {
      thread_local BlockAnimationSpec cached_animation;
      cached_animation = def->Animation;
      return cached_animation;
    }
  }
  return DefaultAnimation;
}

int UBlockRegistry::GetLightEmission(BlockId Id) const
{
  if (Id == BLOCK_AIR)
  {
    return 0;
  }
  if (Definitions)
  {
    if (const BlockDefinition *def = Definitions->GetById(Id))
    {
      return std::clamp(def->Lighting.Emission, 0, 15);
    }
  }
  return 0;
}

uint32_t UBlockRegistry::GetBlockAtlasTexture(BlockId id) const
{
#ifndef CUTUM_PHYSICS_LIGHT_REGISTRY
  if (Textures)
  {
    const auto &map = Textures->GetTextures();
    auto it = map.find(size_t(id));
    if (it != map.end())
      return it->second.GetTexture();
  }
#endif
  return 0;
}

size_t UBlockRegistry::GetTextureId(BlockId Id) const
{
  return static_cast<size_t>(Id);
}

bool UBlockRegistry::HasRenderableTexture(BlockId Id) const
{
  if (Id == BLOCK_AIR)
  {
    return false;
  }
#ifndef CUTUM_PHYSICS_LIGHT_REGISTRY
  if (Textures)
  {
    const auto &map = Textures->GetTextures();
    const auto it = map.find(static_cast<size_t>(Id));
    return it != map.end() && it->second.GetTextureId() != 0;
  }
  if (MergeRegistry)
  {
    if (MergeRegistry->HasBlockId(Id))
    {
      return true;
    }
  }
#endif
  if (Definitions)
  {
    const auto catalog = Definitions->GetCatalogSnapshot();
    if (FindDefinition(catalog, Id) != nullptr)
    {
      return true;
    }
  }
  return false;
}

} // namespace cutum
