#pragma once
#include "Core/Memory/CreaturePoseStorage.h"
#include "Creatures/Visual/CreatureVisualBoneSkeleton.h"
#include <map>
#include <set>
#include <nlohmann/json.hpp>

namespace cutum
{
// One synchronous traversal. Observer containers are outside actor backing.
class ActorStorageCensus
{
  using Source = std::shared_ptr<const ResolvedCreatureAppearance>;
  std::map<Source, size_t, std::owner_less<>> sources;
  std::set<const IUCreatureVisual *> visuals;
  StlSourceStorage copies, shared, poses, matrices, bounds;
  size_t references{}, skeletons{}, bones{};
  bool valid{true};

public:
  void Add(const IUCreatureVisual &visual)
  {
    if (!visuals.insert(&visual).second)
    {
      valid = false;
      return;
    }
    MeasureAppearanceBacking(visual.Appearance, copies);
    if (const auto &source = visual.AppearanceSource)
    {
      ++references;
      auto [it, fresh] = sources.try_emplace(source, 0);
      valid &= it->first.get() == source.get() && source.use_count() > 0;
      ++it->second;
      if (fresh)
        MeasureAppearanceBacking(*source, shared);
    }
    if (auto *s = dynamic_cast<const UCreatureVisualBoneSkeleton *>(&visual))
    {
      ++skeletons;
      bones += s->BonePose.bones.size() + s->CarryPose.bones.size();
      MeasurePoseBacking(s->BonePose, poses);
      MeasurePoseBacking(s->CarryPose, poses);
      matrices.VectorBacking(s->CachedBoneMatrices);
      bounds.Hash(s->AttachmentBounds);
      for (const auto &pair : s->AttachmentBounds)
        bounds.Text(pair.first);
    }
  }

  nlohmann::json Report() const
  {
    StlSourceStorage total;
    bool ok = valid;
    for (auto *part : {&copies, &shared, &poses, &matrices, &bounds})
    {
      ok &= part->bytes.supported && !part->bytes.overflow;
      total.Add(part->bytes.requested);
    }
    return {{"supported", ok && total.bytes.supported && !total.bytes.overflow},
            {"visuals", visuals.size()}, {"skeletons", skeletons}, {"bones", bones},
            {"references", references}, {"sources", sources.size()},
            {"local_bytes", copies.bytes.requested}, {"shared_backing", shared.bytes.requested},
            {"poses", poses.bytes.requested}, {"matrices", matrices.bytes.requested},
            {"bounds", bounds.bytes.requested}, {"selected_bytes", total.bytes.requested}};
  }
};
}
