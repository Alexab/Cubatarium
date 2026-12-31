#pragma once
#include "Core/Memory/StlSourceStorage.h"
#include <cstdint>
namespace cutum
{
struct WorldObjectDefinition;
inline void AddPrefabSource(NameStorageEnvelope &out,const NameStorageEnvelope &part) noexcept
{out.supported=out.supported&&part.supported;out.overflow=out.overflow||part.overflow;NameStorageAdd(out,part.requested);}
inline void SubtractPrefabSource(NameStorageEnvelope &out,const NameStorageEnvelope &part) noexcept
{
  out.supported=out.supported&&part.supported;out.overflow=out.overflow||part.overflow;
  if(part.requested>out.requested){out.supported=false;out.requested=0;}else out.requested-=part.requested;
}
inline NameStorageEnvelope PrefabSourceText(const std::string &text) noexcept
{StlSourceStorage s;s.Text(text);return s.bytes;}
struct PrefabDefinitionRetainedSource
{
  NameStorageEnvelope children{0,StlSourceStorage::SupportedProfile(),false};size_t tags{},voxels{};
  void Tag(const std::string &text) noexcept {AddPrefabSource(children,PrefabSourceText(text));++tags;}
  void Voxel(const std::string &type) noexcept {AddPrefabSource(children,PrefabSourceText(type));++voxels;}
  NameStorageEnvelope Finish(const WorldObjectDefinition &root) const noexcept;
};
struct PrefabDiagnosticRetainedSource
{
  NameStorageEnvelope text{0,StlSourceStorage::SupportedProfile(),false};size_t rows{};
  void Insert(const std::string &key) noexcept {AddPrefabSource(text,PrefabSourceText(key));++rows;}
};
struct PrefabIndexRetainedSource
{
  NameStorageEnvelope data{0,StlSourceStorage::SupportedProfile(),false};size_t rows{};
  void Install(const NameStorageEnvelope &before,const NameStorageEnvelope &after,const std::string *newKey=nullptr) noexcept
  {SubtractPrefabSource(data,before);AddPrefabSource(data,after);if(newKey){AddPrefabSource(data,PrefabSourceText(*newKey));++rows;}}
};
inline void AdvancePrefabSourceRevision(uint64_t &revision,NameStorageEnvelope &source) noexcept
{if(revision==UINT64_MAX){source.supported=false;source.overflow=true;}else ++revision;}
} // namespace cutum
