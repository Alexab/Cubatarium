#include "WorldGen/Features/ObjectFeaturePlacerInternal.h"
#include "Core/Memory/RuntimeInlineSource.h"
#include <list>
#include <utility>

namespace cutum
{

namespace
{

thread_local std::optional<GenerationVoxelMap<int>> gScatterChunkCounts;
thread_local bool gObjectFeatureDiagnosticsEnabled = false;

struct ChunkFeatureDiagnostics
{
  struct CatalogCells
  {
    std::shared_ptr<ObjectFeatureDiagnosticCatalog> Catalog;
    GenerationVector<ObjectFeatureRuleCounters> Cells;
    explicit CatalogCells(
        std::shared_ptr<ObjectFeatureDiagnosticCatalog> catalog)
        : Catalog(std::move(catalog)), Cells(Catalog->RuleCount())
    {
    }
  };
  std::optional<std::list<CatalogCells, UGenerationAllocator<CatalogCells>>>
      Catalogs;
  ObjectFeatureRuleCounters *Selected{nullptr};
  std::string_view SelectedName;

  void Flush() noexcept
  {
    if (Catalogs)
    {
      for (const auto &frame : *Catalogs)
      {
        frame.Catalog->Accumulate(frame.Cells.data(), frame.Cells.size());
      }
    }
  }

  ObjectFeatureRuleCounters *
  Bind(const std::shared_ptr<ObjectFeatureDiagnosticCatalog> &catalog,
       size_t index)
  {
    if (!Catalogs)
    {
      Catalogs.emplace();
    }
    for (auto &frame : *Catalogs)
    {
      if (frame.Catalog == catalog)
      {
        return &frame.Cells.at(index);
      }
    }
    Catalogs->emplace_back(catalog);
    return &Catalogs->back().Cells.at(index);
  }
};

thread_local std::optional<ChunkFeatureDiagnostics> gObjectFeatureChunk;

} // namespace

std::optional<GenerationVoxelMap<int>> &ScatterChunkCountsStorage() noexcept
{
  return gScatterChunkCounts;
}

bool IsObjectFeatureDiagnosticsEnabled() noexcept
{
  return gObjectFeatureDiagnosticsEnabled;
}

ObjectFeatureRuleCounters *BeginObjectFeatureRuleEvaluation(
    ObjectFeaturePool pool, size_t ruleIndex,
    const std::shared_ptr<ObjectFeatureDiagnosticCatalog> &catalog)
{
  if (!gObjectFeatureDiagnosticsEnabled ||
      pool != ObjectFeaturePool::Decoration)
  {
    return nullptr;
  }
  return gObjectFeatureChunk->Bind(catalog, ruleIndex);
}

ObjectFeatureRuleCounters *BindObjectFeatureDiagnosticRule(
    const std::shared_ptr<ObjectFeatureDiagnosticCatalog> &catalog,
    size_t ruleIndex)
{
  return gObjectFeatureChunk->Bind(catalog, ruleIndex);
}

USelectedFeatureProfileScope::USelectedFeatureProfileScope(
    ObjectFeatureRuleCounters *profile, const std::string &name) noexcept
    : Previous(gObjectFeatureChunk->Selected),
      PreviousName(gObjectFeatureChunk->SelectedName)
{
  gObjectFeatureChunk->Selected = profile;
  gObjectFeatureChunk->SelectedName = name;
}

USelectedFeatureProfileScope::~USelectedFeatureProfileScope() noexcept
{
  gObjectFeatureChunk->Selected = Previous;
  gObjectFeatureChunk->SelectedName = PreviousName;
}

ObjectFeatureChunkDiagnosticsScope::ObjectFeatureChunkDiagnosticsScope(
    bool enabled)
{
  ResetScatterChunkCounts();
  gObjectFeatureChunk.reset();
  gObjectFeatureDiagnosticsEnabled = enabled;
  if (enabled)
  {
    gObjectFeatureChunk.emplace();
  }
}

ObjectFeatureChunkDiagnosticsScope::
    ~ObjectFeatureChunkDiagnosticsScope() noexcept
{
  ResetScatterChunkCounts();
  if (gObjectFeatureChunk)
  {
    gObjectFeatureChunk->Flush();
  }
  gObjectFeatureDiagnosticsEnabled = false;
  gObjectFeatureChunk.reset();
}

std::vector<ObjectFeatureRuleProfile> ObjectFeatureDiagnostics::GetSummary()
{
  return GetSnapshot().profiles;
}

ObjectFeatureDiagnosticSnapshot
ObjectFeatureDiagnostics::GetSnapshot(const ObjectFeatureConfig *catalog)
{
  const auto current =
      catalog ? nullptr : UObjectFeatureConfigStorage::GetSnapshot();
  if (!catalog)
  {
    catalog = current.get();
  }
  ObjectFeatureDiagnosticSnapshot result;
  if (!catalog)
  {
    return result;
  }
  const auto state = catalog->Diagnostics.Get(catalog->Decoration);
  result.catalogRevision = state->revision;
  result.catalogRuleCount = state->RuleCount();
  result.catalogNumericCapacityBytes = state->CapacityBytes();
  result.missingWarningCount = state->WarningCount();
  const auto totals = state->CopyTotals();
  for (size_t index = 0; index < totals.size(); ++index)
  {
    if (!totals[index].evaluated && !totals[index].placementAttempts)
    {
      continue;
    }
    ObjectFeatureRuleProfile profile;
    static_cast<ObjectFeatureRuleCounters &>(profile) = totals[index];
    profile.pool = "decoration";
    profile.ruleIndex = index;
    const auto &rule = catalog->Decoration[index];
    profile.featureKey = rule.Mode == ObjectFeatureRuleMode::ScatterBlocks
                             ? rule.Scatter.BlockName
                             : rule.ObjectName;
    result.profiles.push_back(std::move(profile));
  }
  return result;
}

size_t ObjectFeatureDiagnostics::GetThreadScratchBytes()
{
  size_t bytes = 0;
  if (gObjectFeatureChunk && gObjectFeatureChunk->Catalogs)
  {
    for (const auto &frame : *gObjectFeatureChunk->Catalogs)
    {
      bytes += frame.Cells.capacity() * sizeof(ObjectFeatureRuleCounters);
    }
  }
  return bytes;
}

void RecordObjectFeaturePlacementCheck(const std::string &prefabName,
                                       uint64_t voxelVisits,
                                       uint64_t surfaceScans)
{
  if (!gObjectFeatureDiagnosticsEnabled)
  {
    return;
  }
  if (gObjectFeatureChunk->Selected &&
      gObjectFeatureChunk->SelectedName == prefabName)
  {
    gObjectFeatureChunk->Selected->prefabVoxelVisits += voxelVisits;
    gObjectFeatureChunk->Selected->prefabSurfaceScans += surfaceScans;
  }
}

void ResetScatterChunkCounts() { gScatterChunkCounts.reset(); }

size_t GetFeatureRuntimeInlineBytes() noexcept
{
  return sizeof(gScatterChunkCounts) + sizeof(gObjectFeatureDiagnosticsEnabled) +
         sizeof(gObjectFeatureChunk);
}

} // namespace cutum
