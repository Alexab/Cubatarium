#pragma once
#include "Diagnostics/MemoryAccounting/WorldGenSetsRetainedSource.h"

namespace cutum
{
struct WorldGenInputSourceSnapshot
{
  uint64_t revision{},diagnostic_revision{};uintptr_t diagnostic_identity{};
  NameStorageEnvelope payload;
  size_t diagnostic_factory{}; // Already included in payload,never add again.
};
// The two existing world values,with private operation-source metadata.
// No public aggregate or caller-supplied scalar can install a known source.
class WorldGenInputState
{
  WorldGenSets Sets;
  ObjectFeatureConfig Resolved;
  WorldGenSetsRetainedSource SetsSource;
  WorldGenResolvedRetainedSource ResolvedSource;
  uint64_t Revision{1};
  bool Exposed{};
  bool RevisionOverflow{};
  void AdvanceSourceRevision() noexcept;
  void BeginSettingsMutation() noexcept;
  void InstallSettings(WorldGenSets &&sets,const WorldGenSetsRetainedSource &source);
public:
  WorldGenInputState()=default;
  WorldGenInputState(const WorldGenInputState &)=delete;
  WorldGenInputState &operator=(const WorldGenInputState &)=delete;
  WorldGenInputState(WorldGenInputState &&)=delete;
  WorldGenInputState &operator=(WorldGenInputState &&)=delete;
  const WorldGenSets &Settings() const noexcept {return Sets;}
  const ObjectFeatureConfig &ResolvedFeatures() const noexcept {return Resolved;}
  WorldGenSets &EditSettings() noexcept;
  uint64_t SettingsRevision() const noexcept {return Revision;}
  NameStorageEnvelope SettingsPayload() const noexcept
  {
    auto out=SetsSource.Finish(Sets);out.overflow=out.overflow||RevisionOverflow;
    out.supported=out.supported&&!Exposed&&!out.overflow;return out;
  }
  bool ParseSettings(const nlohmann::json &root,std::string &error);
  void AssignDefaults();
  void AssignCopy(const WorldGenSets &source);
  void MoveSettingsFrom(WorldGenInputState &&source);
  void UpgradeSettings(const ObjectFeatureConfig &global,int profile);
  void RebuildResolved(const ObjectFeatureConfig &global,int profile);
  NameStorageEnvelope ResolvedPayload() const noexcept {return ResolvedSource.Finish(Resolved);}
  WorldGenInputSourceSnapshot GetInputSourceSnapshot() const noexcept
  {
    WorldGenInputSourceSnapshot out;out.revision=Revision;out.payload=SettingsPayload();
    AddWorldInputSource(out.payload,ResolvedPayload());const auto diagnostic=Resolved.Diagnostics.Snapshot();
    if(diagnostic){out.diagnostic_revision=diagnostic->revision;out.diagnostic_identity=reinterpret_cast<uintptr_t>(diagnostic.get());
      AddWorldInputSource(out.payload,diagnostic->InputSourcePayload());
      StlSourceStorage factory;factory.SharedObject<ObjectFeatureDiagnosticCatalog>();out.diagnostic_factory=factory.bytes.requested;
      AddWorldInputSource(out.payload,factory.bytes);out.payload.supported=out.payload.supported&&diagnostic->RuleCount()==Resolved.Decoration.size();}
    return out;
  }
};
} // namespace cutum
