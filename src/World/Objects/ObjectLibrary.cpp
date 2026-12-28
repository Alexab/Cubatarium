#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include "World/Objects/ObjectLibrary.h"
#include "Diagnostics/MemoryAccounting/PrefabPublicationHistory.h"
#include "Diagnostics/MemoryAccounting/WorldGenBuildLifetime.h"
#include "Diagnostics/MemoryAccounting/GenerationQueuedInputSource.h"
#include "Core/Platform/Log.h"
#include "Blocks/BlockRegistry.h"
#include "ResourcePacks/BlockNameUtil.h"
#include "ResourcePacks/ResourcePack.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <shared_mutex>
#include <type_traits>

using json = nlohmann::json;

namespace cutum
{
UObjectLibrary::UObjectLibrary() {AdvanceWorldGenMutableInputRevision();}
UObjectLibrary::~UObjectLibrary()
{
  // LoadMerged also retires the swapped-out index through its local library.
  PrefabPublicationHistory::RetireIndex(Objects);
  AdvanceWorldGenMutableInputRevision();
}
NameStorageEnvelope PrefabDefinitionRetainedSource::Finish(const WorldObjectDefinition &root) const noexcept
{
  StlSourceStorage s;s.Text(root.Name);s.Text(root.DisplayName);s.Text(root.SourcePackId);s.VectorBacking(root.Tags);s.VectorBacking(root.voxels);
  AddPrefabSource(s.bytes,children);s.bytes.supported=s.bytes.supported&&tags==root.Tags.size()&&voxels==root.voxels.size()&&std::is_nothrow_move_constructible_v<ObjectVoxel>;return s.bytes;
}

namespace
{

constexpr const char *kDefaultTag = "misc";

ObjectOrigin OriginFromString(const std::string &value)
{
  if (value == "user")
  {
    return ObjectOrigin::User;
  }
  if (value == "imported")
  {
    return ObjectOrigin::Imported;
  }
  if (value == "builtin")
  {
    return ObjectOrigin::Builtin;
  }
  if (value.rfind("pack:", 0) == 0)
  {
    return ObjectOrigin::ResourcePack;
  }
  return ObjectOrigin::Builtin;
}

} // namespace

void UObjectLibrary::LoadDirectory(const std::filesystem::path &folder,
                                   const std::string &namePrefix,
                                   ObjectOrigin origin, UBlockRegistry &registry)
{
  if (!std::filesystem::exists(folder))
  {
    return;
  }
  for (const auto &entry : std::filesystem::directory_iterator(folder))
  {
    if (!entry.is_regular_file() || entry.path().extension() != ".json")
    {
      continue;
    }
    const std::string localName = entry.path().stem().string();
    const std::string registerName =
        namePrefix.empty() ? localName
                           : MakeQualifiedBlockName(namePrefix, localName);
    LoadFile(entry.path().string(), registry, registerName, origin, namePrefix);
  }
}

void UObjectLibrary::LoadDirectoryRecursive(
    const std::filesystem::path &folder, const std::string &namePrefix,
    ObjectOrigin origin, UBlockRegistry &registry)
{
  if (!std::filesystem::exists(folder))
  {
    return;
  }
  for (const auto &entry : std::filesystem::recursive_directory_iterator(folder))
  {
    if (!entry.is_regular_file() || entry.path().extension() != ".json")
    {
      continue;
    }
    const std::string localName = entry.path().stem().string();
    const std::string registerName =
        namePrefix.empty() ? localName
                           : MakeQualifiedBlockName(namePrefix, localName);
    LoadFile(entry.path().string(), registry, registerName, origin, namePrefix);
  }
}

void UObjectLibrary::LoadMerged(
    const std::filesystem::path &baseFolder,
    const std::vector<ResourcePackManifest> &packs, UBlockRegistry &registry)
{
  const CatalogBuildLifetime building(CatalogBuildLifetime::Kind::Prefabs);
  std::lock_guard writer(MutationMutex);
  UObjectLibrary prepared;
  prepared.LoadDirectory(baseFolder, "", ObjectOrigin::Builtin, registry);
  prepared.LoadDirectoryRecursive(baseFolder / "imported", "",
                                 ObjectOrigin::Imported, registry);
  prepared.LoadDirectoryRecursive(baseFolder / "user", "", ObjectOrigin::User, registry);
  for (const auto &pack : packs)
  {
    prepared.LoadDirectoryRecursive(pack.Root / "objects", pack.Id,
                                    ObjectOrigin::ResourcePack, registry);
  }
  // Prepare the existing stdout diagnostic before replacing live data. Avoid
  // a duplicate glog record: its stream constructor is not refusal-safe.
  const std::string summary = "UObjectLibrary: loaded " +
      std::to_string(prepared.Objects.size()) + " objects base=" + baseFolder.string();
  std::cout << summary << std::endl;
  std::unique_lock lock(ObjectsMutex);
  static_assert(noexcept(Objects.swap(prepared.Objects)));
  static_assert(noexcept(LoggedUnknownTypes.swap(prepared.LoggedUnknownTypes)));
  Objects.swap(prepared.Objects);
  LoggedUnknownTypes.swap(prepared.LoggedUnknownTypes);
  std::swap(EntrySource,prepared.EntrySource);std::swap(DiagnosticSource,prepared.DiagnosticSource);
  AdvancePrefabSourceRevision(InputRevision,EntrySource.data);
  AdvanceWorldGenMutableInputRevision();
}

void UObjectLibrary::Load(const std::string &objects_folder,
                          UBlockRegistry &registry)
{
  LoadMerged(std::filesystem::path(objects_folder), {}, registry);
}

WorldObjectDefinition CompilePrefabCatalog(const json &data, UBlockRegistry &registry,
    const std::string &path, const std::string &registerName, ObjectOrigin origin,
    const std::string &sourcePackId, std::unordered_set<std::string> &loggedUnknownTypes,
    NameStorageEnvelope *completedSource,PrefabDiagnosticRetainedSource *diagnosticSource)
{
  if(completedSource)*completedSource={};PrefabDefinitionRetainedSource source;
  WorldObjectDefinition object;
  object.Name = registerName.empty()
                    ? data.value("name",
                                 std::filesystem::path(path).stem().string())
                    : registerName;
  if (data.contains("tags") && data["tags"].is_array())
  {
    for (const auto &tag : data["tags"])
    {
      if (tag.is_string())
      {
        object.Tags.push_back(tag.get<std::string>());
        if(completedSource)source.Tag(object.Tags.back());
      }
    }
  }
  if (object.Tags.empty())
  {
    object.Tags.push_back(kDefaultTag);
    if(completedSource)source.Tag(object.Tags.back());
  }
  object.DisplayName = data.value("displayName", object.Name);
  object.Origin = data.contains("origin")
                      ? OriginFromString(data["origin"].get<std::string>())
                      : origin;
  object.SourcePackId = sourcePackId;
  object.Hidden = data.value("visibility", "") == "hidden";
  if (data.contains("placement") && data["placement"].is_object())
  {
    const json &placement = data["placement"];
    object.PlacementYOffset =
        placement.value("y_offset", object.PlacementYOffset);
    const std::string mode = placement.value("mode", std::string{});
    if (mode == "surface_layer")
    {
      object.PlacementMode = ObjectPlacementMode::SurfaceLayer;
    }
    else if (mode == "vertical_plant")
    {
      object.PlacementMode = ObjectPlacementMode::VerticalPlant;
    }
  }

  if (data.contains("anchor") && data["anchor"].is_array() &&
      data["anchor"].size() == 3)
  {
    object.anchor =
        glm::ivec3(data["anchor"][0].get<int>(), data["anchor"][1].get<int>(),
                   data["anchor"][2].get<int>());
  }

  object.boundsMin = glm::ivec3(std::numeric_limits<int>::max());
  object.boundsMax = glm::ivec3(std::numeric_limits<int>::min());

  for (const auto &blockEntry : data.at("blocks"))
  {
    const int dx = blockEntry.at("dx").get<int>();
    const int dy = blockEntry.at("dy").get<int>();
    const int dz = blockEntry.at("dz").get<int>();
    const std::string type = blockEntry.at("type").get<std::string>();
    const BlockId Id = registry.GetPackBlockIdByTypeName(type);
    if (Id == BLOCK_AIR)
    {
      const std::string logKey = object.Name + '\x1f' + type + '\x1f' +
                                 sourcePackId;
      const auto inserted=loggedUnknownTypes.insert(logKey);
      if (inserted.second)
      {
        if(diagnosticSource)diagnosticSource->Insert(*inserted.first);
        std::cerr << "UObjectLibrary: unknown type (object=" << object.Name
                  << ",type=" << type << ",pack=" << sourcePackId
                  << ",path=" << path << ")" << std::endl;
      }
      continue;
    }
    ObjectVoxel voxel;
    voxel.offset = glm::ivec3(dx, dy, dz);
    voxel.Type = type;
    voxel.Id = Id;
    object.voxels.push_back(voxel);
    if(completedSource)source.Voxel(object.voxels.back().Type);

    const glm::ivec3 worldOffset = object.anchor + voxel.offset;
    object.boundsMin = glm::min(object.boundsMin, worldOffset);
    object.boundsMax = glm::max(object.boundsMax, worldOffset);
  }

  if(completedSource)*completedSource=source.Finish(object);
  return object;
}

bool UObjectLibrary::LoadFile(const std::string &path, UBlockRegistry &registry,
                              const std::string &registerName,
                              ObjectOrigin origin,
                              const std::string &sourcePackId)
{
  const CatalogBuildLifetime candidateScope(CatalogBuildLifetime::Candidate::PrefabFile);
  std::ifstream file(path);
  if (!file.is_open())
  {
    return false;
  }

  try
  {
    auto data = ParseAndCloseCatalogFileJson(file,CatalogJsonKind::Prefab);
    NameStorageEnvelope body;
    auto object = CompilePrefabCatalog(data, registry, path, registerName, origin,
                                       sourcePackId, LoggedUnknownTypes,&body,&DiagnosticSource);

    if (object.voxels.empty())
    {
      std::cerr << "UObjectLibrary: empty object skipped: " << path << std::endl;
      return false;
    }

    std::unique_lock lock(ObjectsMutex);
    auto stored =
        std::make_shared<WorldObjectDefinition>(std::move(object));
    // Capture name before/via stored: `Objects[object.Name] = make_shared(move(object))`
    // is undefined-order and collapses every entry onto key "" after move.
    ImmutableCatalogInputSource source;
    CaptureDefinitionSource(source,stored,body); // Actual successful prefab definition birth emission.
    InstallDefinition(stored,source);
    return true;
  }
  catch (const json::exception &e)
  {
    std::cerr << "UObjectLibrary: JSON error in " << path << ": " << e.what()
              << std::endl;
    return false;
  }
}

void UObjectLibrary::CaptureDefinitionSource(ImmutableCatalogInputSource &out,const std::shared_ptr<const WorldObjectDefinition> &root,const NameStorageEnvelope &body) noexcept
{out.Declare(root,ImmutableCatalogInputSource::Kind::Prefab,body);}

void UObjectLibrary::InstallDefinition(const std::shared_ptr<const WorldObjectDefinition> &root,const ImmutableCatalogInputSource &source)
{
  auto found=Objects.find(root->Name);const bool fresh=found==Objects.end();
  const auto before=fresh?NameStorageEnvelope{0,StlSourceStorage::SupportedProfile(),false}:found->second.source.ReadFor(found->second.definition,ImmutableCatalogInputSource::Kind::Prefab);
  const auto after=source.ReadFor(root,ImmutableCatalogInputSource::Kind::Prefab);PrefabStoredDefinition next{root,source};
  if(fresh){found=Objects.emplace(root->Name,std::move(next)).first;EntrySource.Install(before,after,&found->first);}
  else{PrefabPublicationHistory::Retire(found->second);found->second=std::move(next);EntrySource.Install(before,after);}
  AdvanceWorldGenMutableInputRevision();
}

std::shared_ptr<WorldObjectDefinition> UObjectLibrary::CloneForRebind(const WorldObjectDefinition &root,NameStorageEnvelope &body)
{
  body={};auto next=std::make_shared<WorldObjectDefinition>();PrefabDefinitionRetainedSource source;
  next->Name=root.Name;next->DisplayName=root.DisplayName;next->SourcePackId=root.SourcePackId;next->Origin=root.Origin;
  next->PlacementYOffset=root.PlacementYOffset;next->PlacementMode=root.PlacementMode;next->anchor=root.anchor;next->boundsMin=root.boundsMin;next->boundsMax=root.boundsMax;next->Hidden=root.Hidden;
  next->Tags.reserve(root.Tags.size());for(const auto &tag:root.Tags){next->Tags.push_back(tag);source.Tag(next->Tags.back());}
  next->voxels.reserve(root.voxels.size());for(const auto &voxel:root.voxels){next->voxels.push_back(voxel);source.Voxel(next->voxels.back().Type);}
  body=source.Finish(*next);return next;
}

void UObjectLibrary::RebindBlockIds(UBlockRegistry &registry)
{
  const CatalogBuildLifetime building(CatalogBuildLifetime::Kind::Rebind);
  std::lock_guard writer(MutationMutex);
  std::unique_lock lock(ObjectsMutex);
  using Pending = PrefabRebindPending;
  std::vector<Pending> pending;
  std::optional<decltype(LoggedUnknownTypes)> diagnostics;
  PrefabDiagnosticRetainedSource nextDiagnostic;auto nextEntries=EntrySource;
  for (auto &pair : Objects)
  {
    if (!pair.second.definition)
    {
      continue;
    }
    std::shared_ptr<WorldObjectDefinition> updated;
    NameStorageEnvelope updatedBody;
    for (size_t index = 0; index < pair.second.definition->voxels.size(); ++index)
    {
      const ObjectVoxel &voxel = pair.second.definition->voxels[index];
      if (voxel.Type.empty())
      {
        continue;
      }
      const BlockId id = registry.GetPackBlockIdByTypeName(voxel.Type);
      if (voxel.Id != id)
      {
        if (!updated)
        {
          updated = CloneForRebind(*pair.second.definition,updatedBody);
        }
        updated->voxels[index].Id = id;
      }
      if (id == BLOCK_AIR)
      {
        const WorldObjectDefinition &object = *pair.second.definition;
        const std::string logKey = object.Name + '\x1f' + voxel.Type + '\x1f' +
                                   object.SourcePackId;
        if (!LoggedUnknownTypes.count(logKey))
        {
          if (!diagnostics)
          {
            diagnostics.emplace();diagnostics->rehash(LoggedUnknownTypes.bucket_count());
            for(const auto &key:LoggedUnknownTypes){const auto inserted=diagnostics->insert(key);if(inserted.second)nextDiagnostic.Insert(*inserted.first);}
          }
          const auto inserted=diagnostics->insert(logKey);
          if (inserted.second)
          {
            nextDiagnostic.Insert(*inserted.first);
            std::cerr << "UObjectLibrary: rebind failed (object=" << object.Name
                      << ",type=" << voxel.Type << ",pack=" << object.SourcePackId
                      << "); voxel reset to AIR" << std::endl;
          }
        }
      }
    }
    if (updated)
    {
      if (pending.empty())
      {
        pending.reserve(Objects.size());
      }
      const std::shared_ptr<const WorldObjectDefinition> published=updated;
      ImmutableCatalogInputSource source;CaptureDefinitionSource(source,published,updatedBody);
      const auto before=pair.second.source.ReadFor(pair.second.definition,ImmutableCatalogInputSource::Kind::Prefab);
      const auto after=source.ReadFor(published,ImmutableCatalogInputSource::Kind::Prefab);nextEntries.Install(before,after);
      pending.push_back({&pair.second,{std::move(updated),source}});
    }
  }
  // All lookups, clones, diagnostics and growth finish before the first commit.
  static_assert(std::is_nothrow_move_assignable_v<PrefabStoredDefinition>);
  static_assert(noexcept(LoggedUnknownTypes.swap(*diagnostics)));
  for (auto &entry : pending)
  {
    PrefabPublicationHistory::Retire(*entry.slot);
    *entry.slot = std::move(entry.next);
  }
  if (diagnostics)
  {
    LoggedUnknownTypes.swap(*diagnostics);
    DiagnosticSource=nextDiagnostic;
  }
  if(!pending.empty()||diagnostics){EntrySource=nextEntries;AdvancePrefabSourceRevision(InputRevision,EntrySource.data);AdvanceWorldGenMutableInputRevision();}
}

bool UObjectLibrary::ValidateCriticalPrefabs() const
{
  static const char *kRequired[] = {"deco_log_pine", "path_cobble_3x3",
                                    "campfire_ring"};
  bool ok = true;
  size_t map_size = 0;
  {
    std::shared_lock lock(ObjectsMutex);
    map_size = Objects.size();
  }
  for (const char *name : kRequired)
  {
    const auto prefab = GetShared(name);
    if (!prefab || prefab->voxels.empty())
    {
      const std::string msg =
          std::string("CRITICAL prefab missing or empty: ") + name +
          " (mapSize=" + std::to_string(map_size) + ")";
      std::cerr << "UObjectLibrary: " << msg << std::endl;
      CubatariumLogError("ObjectLibrary", msg);
      ok = false;
      continue;
    }
    for (const ObjectVoxel &voxel : prefab->voxels)
    {
      if (voxel.Id == BLOCK_AIR)
      {
        const std::string msg =
            std::string("CRITICAL prefab '") + name +
            "' has unresolved block type '" + voxel.Type + "'";
        std::cerr << "UObjectLibrary: " << msg << std::endl;
        CubatariumLogError("ObjectLibrary", msg);
        ok = false;
      }
    }
  }
  return ok;
}

std::shared_ptr<const WorldObjectDefinition>
UObjectLibrary::GetShared(const std::string &Name) const
{
  std::shared_lock lock(ObjectsMutex);
  const auto it = Objects.find(Name);
  if (it == Objects.end())
  {
    return nullptr;
  }
  return it->second.definition;
}

CatalogInputSourcePublication<WorldObjectDefinition> UObjectLibrary::GetInputSourceSnapshot(const std::string &Name) const
{
  std::shared_lock lock(ObjectsMutex);const auto found=Objects.find(Name);if(found==Objects.end())return {};
  return {found->second.definition,found->second.source};
}
PrefabLibraryInputSourceSnapshot UObjectLibrary::GetInputFamilySourceSnapshot() const
{
  std::shared_lock lock(ObjectsMutex);StlSourceStorage s;s.Hash(Objects);s.Hash(LoggedUnknownTypes);AddPrefabSource(s.bytes,EntrySource.data);AddPrefabSource(s.bytes,DiagnosticSource.text);
  s.bytes.supported=s.bytes.supported&&EntrySource.rows==Objects.size()&&DiagnosticSource.rows==LoggedUnknownTypes.size();return {InputRevision,s.bytes,Objects.size()};
}

const WorldObjectDefinition *UObjectLibrary::Get(const std::string &Name) const
{
  auto &keep=ThreadReadKeep();
  keep = GetShared(Name);
  return keep.get();
}

std::vector<std::string> UObjectLibrary::ListNames() const
{
  std::shared_lock lock(ObjectsMutex);
  std::vector<std::string> names;
  names.reserve(Objects.size());
  for (const auto &entry : Objects)
  {
    if (entry.second.definition && !entry.second.definition->Hidden)
    {
      names.push_back(entry.first);
    }
  }
  return names;
}

std::string UObjectLibrary::GetDisplayName(const std::string &Name) const
{
  const WorldObjectDefinition *object = Get(Name);
  if (!object || object->DisplayName.empty())
  {
    return Name;
  }
  return object->DisplayName;
}

std::vector<std::string> UObjectLibrary::GetTags(const std::string &Name) const
{
  const WorldObjectDefinition *object = Get(Name);
  if (!object || object->Tags.empty())
  {
    return {kDefaultTag};
  }
  return object->Tags;
}

ObjectOrigin UObjectLibrary::GetOrigin(const std::string &Name) const
{
  const WorldObjectDefinition *object = Get(Name);
  if (!object)
  {
    return ObjectOrigin::Builtin;
  }
  return object->Origin;
}

} // namespace cutum
