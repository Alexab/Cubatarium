#include "Blocks/BlockRegistry.h"
#include "Blocks/BlockCatalogQueries.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Diagnostics/MemoryAccounting/CatalogNameBuffer.h"
#include "World/Physics/MaterialReactionRulesRegistry.h"
#include <algorithm>
#include <atomic>

namespace cutum
{

namespace
{

std::atomic<const BlockTextureLookupHooks *> gTextureLookupHooks{nullptr};
std::atomic<const BlockMergeLookupHooks *> gMergeLookupHooks{nullptr};

using RegistryName =
    CatalogNameBuffer::Local<CatalogNameBuffer::Source::Registry>;

RegistryName &CallingRegistryName() noexcept
{
  thread_local RegistryName name;
  return name;
}

} // namespace

void UBlockRegistry::RegisterTextureLookupHooks(
    const BlockTextureLookupHooks *hooks) noexcept
{
  gTextureLookupHooks.store(hooks, std::memory_order_release);
}

void UBlockRegistry::RegisterMergeLookupHooks(
    const BlockMergeLookupHooks *hooks) noexcept
{
  gMergeLookupHooks.store(hooks, std::memory_order_release);
}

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
  std::unique_lock lock(MapsMutex);
  MergeRegistry = std::move(merge_registry);
  RebuildMapsLocked();
}

void UBlockRegistry::SetDefinitions(
    std::shared_ptr<UBlockDefinitionStorage> definitions)
{
  std::unique_lock lock(MapsMutex);
  std::unique_lock defLock(DefinitionsMutex);
  Definitions = std::move(definitions);
  if (Maps.revision)
  {
    ++Maps.revision;
  }
}

void UBlockRegistry::Reload() { RebuildMaps(); }

const UBlockDefinitionStorage *UBlockRegistry::GetDefinitions() const
{
  std::shared_lock lock(DefinitionsMutex);
  return Definitions.get();
}

std::shared_ptr<UBlockDefinitionStorage>
UBlockRegistry::GetDefinitionsShared() const
{
  std::shared_lock lock(DefinitionsMutex);
  return Definitions;
}

std::shared_ptr<UBlockMergeRegistry>
UBlockRegistry::GetMergeRegistrySnapshot() const
{
  std::shared_lock lock(MapsMutex);
  return MergeRegistry;
}

void UBlockRegistry::RebuildMaps()
{
  std::unique_lock lock(MapsMutex);
  RebuildMapsLocked();
}

void UBlockRegistry::RebuildMapsLocked()
{
  // An interrupted rebuild leaves no usable declaration until a full retry.
  if (Maps.revision)
  {
    ++Maps.revision;
  }
  Maps.identity = 0;
  NameToId.clear();
  IdToName.clear();
  StlSourceStorage strings;
  const auto install = [&](const std::string &name, BlockId id)
  {
    const auto inserted = NameToId.insert_or_assign(name, id);
    if (inserted.second)
    {
      strings.Text(inserted.first->first);
    }
    auto &reverse = IdToName[id];
    StlSourceStorage prior;
    prior.Text(reverse);
    if (prior.bytes.overflow ||
        prior.bytes.requested > strings.bytes.requested)
    {
      strings.bytes.supported = false;
    }
    else
    {
      strings.bytes.requested -= prior.bytes.requested;
    }
    reverse = name;
    strings.Text(reverse);
  };
  const auto finish = [&]
  {
    StlSourceStorage tables;
    StlSourceStorage token;
    tables.Hash(NameToId);
    tables.Hash(IdToName);
    token.SharedObject<const unsigned char>();
    if (!strings.bytes.supported || strings.bytes.overflow ||
        !tables.bytes.supported || tables.bytes.overflow ||
        !token.bytes.supported || token.bytes.overflow)
    {
      return;
    }
    Maps = {Maps.revision, reinterpret_cast<uintptr_t>(LifetimeIdentity.get()),
            tables.bytes.requested, strings.bytes.requested,
            token.bytes.requested};
  };

  if (MergeRegistry)
  {
    if (const auto *hooks = gMergeLookupHooks.load(std::memory_order_acquire);
        hooks && hooks->SnapshotNameToId)
    {
      const auto nameToId = hooks->SnapshotNameToId(MergeRegistry.get());
      for (const auto &entry : nameToId)
      {
        install(entry.first, entry.second);
      }
      return finish();
    }
  }

  std::shared_ptr<UBlockDefinitionStorage> definitions;
  {
    std::shared_lock defLock(DefinitionsMutex);
    definitions = Definitions;
  }
  if (definitions)
  {
    const auto catalog = definitions->GetCatalogSnapshot();
    if (catalog)
    {
      for (const auto &entry : catalog->ById)
      {
        install(entry.second.Name, entry.first);
      }
    }
  }

  if (Textures)
  {
    if (const auto *hooks = gTextureLookupHooks.load(std::memory_order_acquire);
        hooks && hooks->ForEachEntry)
    {
      struct InstallContext
      {
        decltype(install) *InstallFn;
      };
      InstallContext ctx{&install};
      hooks->ForEachEntry(
          Textures.get(),
          [](void *rawCtx, const std::string &name, BlockId id)
          {
            auto *typed = static_cast<InstallContext *>(rawCtx);
            (*typed->InstallFn)(name, id);
          },
          &ctx);
    }
  }
  finish();
}

std::shared_ptr<const BlockDefinitionCatalog>
UBlockRegistry::GetDefinitionsCatalogSnapshot() const
{
  std::shared_lock lock(DefinitionsMutex);
  return Definitions ? Definitions->GetCatalogSnapshot() : nullptr;
}

BlockId UBlockRegistry::ResolveTypeNameImpl(const std::string &name,
                                            bool allowSynthetic) const
{
  if (const auto merge = GetMergeRegistrySnapshot())
  {
    if (const auto *hooks = gMergeLookupHooks.load(std::memory_order_acquire))
    {
      if (allowSynthetic && hooks->ResolveName)
      {
        return hooks->ResolveName(merge.get(), name);
      }
      if (!allowSynthetic && hooks->LookupBlockName)
      {
        return hooks->LookupBlockName(merge.get(), name);
      }
    }
  }
  {
    std::shared_lock defLock(DefinitionsMutex);
    if (Definitions)
    {
      if (const BlockDefinitionCatalog *catalog = Definitions->GetCatalogFast())
      {
        const auto nameIt = catalog->NameToId.find(name);
        if (nameIt != catalog->NameToId.end())
        {
          return nameIt->second;
        }
      }
    }
  }
  {
    std::shared_lock lock(MapsMutex);
    const auto it = NameToId.find(name);
    if (it != NameToId.end())
    {
      return it->second;
    }
  }
  if (Textures)
  {
    if (const auto *hooks = gTextureLookupHooks.load(std::memory_order_acquire);
        hooks && hooks->LookupTypeIdByName)
    {
      const BlockId id = hooks->LookupTypeIdByName(Textures.get(), name);
      if (id != BLOCK_AIR)
      {
        return id;
      }
    }
  }
  return BLOCK_AIR;
}

BlockId UBlockRegistry::GetPackBlockIdByTypeName(const std::string &Name) const
{
  return ResolveTypeNameImpl(Name, false);
}

BlockId UBlockRegistry::GetIdByTypeName(const std::string &Name) const
{
  return ResolveTypeNameImpl(Name, true);
}

std::string &UBlockRegistry::ThreadNameKeep()
{
  return CallingRegistryName().Value();
}

const std::string &UBlockRegistry::GetThreadNameForCensus()
{
  return ThreadNameKeep();
}

RuntimeTextInputSourceSnapshot
UBlockRegistry::GetCallingThreadNameInputSourceSnapshot() noexcept
{
  static std::atomic<uint64_t> clock{0};
  static thread_local const uint64_t incarnation =
      IssueRuntimeTextThreadIncarnation(clock);
  const auto &name = ThreadNameKeep();
  auto out = ReadRuntimeLabelInputSource(name);
  // The actual merge lookup first copies into its own calling-thread string,
  // then the registry copies that value. Both backings survive the query.
  RuntimeTextInputSourceSnapshot merge{};
  if (const auto *hooks = gMergeLookupHooks.load(std::memory_order_acquire);
      hooks && hooks->GetCallingThreadNameSnapshot)
  {
    merge = hooks->GetCallingThreadNameSnapshot();
  }
  else
  {
    static const std::string empty;
    merge = ReadRuntimeLabelInputSource(empty);
  }
  out.requests[0] = merge.payload.requested;
  NameStorageAdd(out.payload, merge.payload.requested);
  out.payload.supported = out.payload.supported && merge.payload.supported;
  out.payload.overflow = out.payload.overflow || merge.payload.overflow;
  out.identity = reinterpret_cast<uintptr_t>(&name);
  out.incarnation = incarnation;
  out.payload.supported = out.payload.supported && incarnation != 0;
  return out;
}

void UBlockRegistry::ReleaseThreadName() noexcept
{
  CallingRegistryName().Clear();
}

const std::string &UBlockRegistry::GetTypeNameById(BlockId Id) const
{
  static const std::string empty;
  auto &cachedName = CallingRegistryName();
  if (const auto merge = GetMergeRegistrySnapshot())
  {
    if (const auto *hooks = gMergeLookupHooks.load(std::memory_order_acquire);
        hooks && hooks->GetTypeNameById)
    {
      if (const std::string *name = hooks->GetTypeNameById(merge.get(), Id))
      {
        return cachedName.Assign(*name);
      }
    }
  }
  {
    std::shared_lock defLock(DefinitionsMutex);
    if (Definitions)
    {
      if (const BlockDefinition *def = Definitions->GetByIdFast(Id))
      {
        return cachedName.Assign(def->Name);
      }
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
  if (Textures)
  {
    if (const auto *hooks = gTextureLookupHooks.load(std::memory_order_acquire);
        hooks && hooks->FindNameById)
    {
      if (const std::string *name = hooks->FindNameById(Textures.get(), Id))
      {
        return *name;
      }
    }
  }
  return empty;
}

BlockPhysicsProfile UBlockRegistry::Physics(BlockId Id) const
{
  if (Id == BLOCK_AIR)
  {
    return SolidDefault;
  }
  std::shared_lock defLock(DefinitionsMutex);
  if (Definitions)
  {
    if (const BlockDefinition *def = Definitions->GetByIdFast(Id))
    {
      return def->Physics;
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
  std::shared_lock defLock(DefinitionsMutex);
  if (Definitions)
  {
    return CatalogBlocksMovement(Definitions->GetCatalogFast(), Id);
  }
  return true;
}

bool UBlockRegistry::IsSolid(BlockId Id) const { return BlocksMovement(Id); }

bool UBlockRegistry::IsFallingBlock(BlockId Id) const
{
  if (Id == BLOCK_AIR)
  {
    return false;
  }
  std::shared_lock defLock(DefinitionsMutex);
  if (Definitions)
  {
    return CatalogIsFallingBlock(Definitions->GetCatalogFast(), Id);
  }
  return false;
}

bool UBlockRegistry::IsLiquid(BlockId Id) const
{
  if (Id == BLOCK_AIR)
  {
    return false;
  }
  std::shared_lock defLock(DefinitionsMutex);
  if (Definitions)
  {
    return CatalogIsLiquid(Definitions->GetCatalogFast(), Id);
  }
  return false;
}

bool UBlockRegistry::IsFloodable(BlockId Id) const
{
  if (Id == BLOCK_AIR)
  {
    return false;
  }
  std::shared_lock defLock(DefinitionsMutex);
  if (Definitions)
  {
    return CatalogIsFloodable(Definitions->GetCatalogFast(), Id);
  }
  return false;
}

bool UBlockRegistry::IsFluidPermeable(BlockId Id) const
{
  if (Id == BLOCK_AIR)
  {
    return false;
  }
  std::shared_lock defLock(DefinitionsMutex);
  if (Definitions)
  {
    return CatalogIsFluidPermeable(Definitions->GetCatalogFast(), Id);
  }
  return false;
}

bool UBlockRegistry::IsFlammable(BlockId Id) const
{
  if (Id == BLOCK_AIR)
  {
    return false;
  }
  std::shared_lock defLock(DefinitionsMutex);
  if (Definitions)
  {
    return CatalogIsFlammable(Definitions->GetCatalogFast(), Id);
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
  std::shared_lock defLock(DefinitionsMutex);
  if (Definitions)
  {
    if (const BlockDefinition *def = Definitions->GetByIdFast(Id))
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
  std::shared_lock defLock(DefinitionsMutex);
  if (Definitions)
  {
    return CatalogIsTransparent(Definitions->GetCatalogFast(), Id);
  }
  return false;
}

BlockRenderStyle UBlockRegistry::GetRenderStyle(BlockId Id) const
{
  std::shared_lock defLock(DefinitionsMutex);
  if (Definitions)
  {
    return CatalogGetRenderStyle(Definitions->GetCatalogFast(), Id);
  }
  return BlockRenderStyle::UCube;
}

std::optional<FluidViewProfile> UBlockRegistry::GetFluidView(BlockId Id) const
{
  std::shared_lock defLock(DefinitionsMutex);
  if (Definitions)
  {
    if (const BlockDefinition *def = Definitions->GetByIdFast(Id))
    {
      if (def->Render.Style == BlockRenderStyle::Fluid ||
          def->Render.Style == BlockRenderStyle::Cross ||
          def->Render.FluidView.OverlayAlpha > 0.0f)
      {
        return def->Render.FluidView;
      }
    }
  }
  return std::nullopt;
}

BlockAnimationSpec UBlockRegistry::Animation(BlockId Id) const
{
  std::shared_lock defLock(DefinitionsMutex);
  if (Definitions)
  {
    if (const BlockDefinition *def = Definitions->GetByIdFast(Id))
    {
      return def->Animation;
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
  std::shared_lock defLock(DefinitionsMutex);
  if (Definitions)
  {
    return CatalogGetLightEmission(Definitions->GetCatalogFast(), Id);
  }
  return 0;
}

uint32_t UBlockRegistry::GetBlockAtlasTexture(BlockId id) const
{
  if (Textures)
  {
    if (const auto *hooks = gTextureLookupHooks.load(std::memory_order_acquire);
        hooks && hooks->GetAtlasTexture)
    {
      return hooks->GetAtlasTexture(Textures.get(), id);
    }
  }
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
  if (Textures)
  {
    if (const auto *hooks = gTextureLookupHooks.load(std::memory_order_acquire);
        hooks && hooks->HasLoadedGpuTexture)
    {
      return hooks->HasLoadedGpuTexture(Textures.get(), Id);
    }
  }
  if (const auto merge = GetMergeRegistrySnapshot())
  {
    if (const auto *hooks = gMergeLookupHooks.load(std::memory_order_acquire);
        hooks && hooks->HasBlockId && hooks->HasBlockId(merge.get(), Id))
    {
      return true;
    }
  }
  {
    std::shared_lock defLock(DefinitionsMutex);
    if (Definitions && Definitions->GetByIdFast(Id) != nullptr)
    {
      return true;
    }
  }
  return false;
}

} // namespace cutum
