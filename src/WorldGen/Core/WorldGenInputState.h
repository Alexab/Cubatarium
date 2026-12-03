#pragma once
#include "WorldGen/Core/WorldGenSetsRetainedSource.h"

namespace cutum
{
// The two existing world values,with private operation-source metadata.
// No public aggregate or caller-supplied scalar can install a known source.
class WorldGenInputState
{
  WorldGenSets Sets;
  ObjectFeatureConfig Resolved;
  WorldGenSetsRetainedSource SetsSource;
  uint64_t Revision{1};
  bool Exposed{};
  bool RevisionOverflow{};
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
};
} // namespace cutum
