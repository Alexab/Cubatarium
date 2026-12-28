#pragma once
#include "Diagnostics/MemoryAccounting/CreaturePoseStorage.h"
#include "Creatures/Visual/CreatureVisualBoneSkeleton.h"
#include "Creatures/Visual/BoneSkeleton/BoneSkeletonHierarchy.h"
#include "Creatures/Visual/CreatureVisualGltf.h"
#include "World/Core/World.h"
#include <map>
#include <set>
#include <nlohmann/json.hpp>

namespace cutum
{
// One synchronous traversal. Observer containers are outside actor backing.
class ActorStorageCensus
{
  using Source = std::shared_ptr<const ResolvedCreatureAppearance>;
  struct Uses { bool cached{}, visible{}; };
  std::map<Source, Uses, std::owner_less<>> sources;
  std::set<const UWorld *> worlds;
  std::set<const IUCreatureVisual *> visuals;
  StlSourceStorage copies, shared, poses, matrices, bounds;
  size_t references{}, skeletons{}, bones{};
  bool valid{true};
  StlSourceStorage table, controls, scratch;
  size_t entries{};
  StlSourceStorage hierarchy, skin, clips, names;
  size_t hierarchies{}, gltf{}, palettes{};

  void Track(const Source &source, bool cached)
  {
    if (!source || !source.use_count())
    {
      valid = false;
      return;
    }
    auto [it, fresh] = sources.try_emplace(source);
    valid &= it->first.get() == source.get();
    if (fresh)
      MeasureAppearanceBacking(*source, shared);
    auto &uses = it->second;
    // WorldEnvironment creates these roots with make_shared<const ...>.
    if (cached && !uses.cached)
      controls.SharedObject<const ResolvedCreatureAppearance>();
    uses.cached |= cached;
    uses.visible |= !cached;
  }

public:
  void AddWorld(const UWorld &world)
  {
    if (!worlds.insert(&world).second)
    {
      valid = false;
      return;
    }
    const auto &environment = world.Environment;
    scratch.Text(environment.AppearanceKeyScratch);
    table.Hash(environment.CreatureAppearanceCache);
    for (const auto &[key, source] : environment.CreatureAppearanceCache)
    {
      ++entries;
      table.Text(key);
      Track(source, true);
    }
  }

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
      Track(source, false);
    }
    if (const auto *base = dynamic_cast<const UCreatureVisualBase *>(&visual))
    {
      names.Text(base->SpeciesId);
      names.Text(base->DefaultTextureKey);
    }
    if (const auto *g = dynamic_cast<const UCreatureVisualGltf *>(&visual))
    {
      ++gltf;
      names.Text(g->LoadedSpecies);
      names.Text(g->LoadedFile);
      names.Text(g->LoadedDirectory);
      names.Text(g->ModelFile);
      clips.Text(g->ClipClock.Clip);
      clips.Text(g->ClipClock.FadeClip);
      clips.Hash(g->ClipClock.Phases);
      for (const auto &phase : g->ClipClock.Phases)
        clips.Text(phase.first);
      skin.VectorBacking(g->SkinScratch.locals);
      skin.VectorBacking(g->SkinScratch.globals);
      skin.VectorBacking(g->SkinScratch.globalReady);
      // The submitted palette may still be held by the previous draw queue.
      // Its backing is joined in VisualAssetCensus, never added here.
      palettes += bool(g->BoneMatrices);
    }
    if (auto *s = dynamic_cast<const UCreatureVisualBoneSkeleton *>(&visual))
    {
      names.Text(s->LoadedSpecies);
      names.Text(s->LoadedFile);
      names.Text(s->LoadedGeometry);
      names.Text(s->LoadedDirectory);
      names.Text(s->GeometryId);
      names.Text(s->TextureStem);
      if (const auto &h = s->Hierarchy)
      {
        ++hierarchies;
        hierarchy.Add(sizeof(BoneSkeletonHierarchy));
        hierarchy.VectorBacking(h->parentIndices);
        valid &= h->parentIndices.size() == h->Geometry.bones.size();
        MeasureSkeletonGeometry(h->Geometry, hierarchy);
      }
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
    size_t cached = 0, visible = 0, both = 0;
    for (const auto &[source, uses] : sources)
    {
      cached += uses.cached;
      visible += uses.visible;
      both += uses.cached && uses.visible;
    }
    for (auto *part : {&copies, &shared, &poses, &matrices, &bounds, &table, &controls, &scratch,
                       &hierarchy, &skin, &clips, &names})
    {
      ok &= part->bytes.supported && !part->bytes.overflow;
      total.Add(part->bytes.requested);
    }
    return {{"supported", ok && total.bytes.supported && !total.bytes.overflow},
            {"visuals", visuals.size()}, {"skeletons", skeletons}, {"bones", bones},
            {"hierarchies", hierarchies}, {"gltf", gltf}, {"palettes", palettes},
            {"hierarchy_bytes", hierarchy.bytes.requested}, {"skin_bytes", skin.bytes.requested},
            {"clip_bytes", clips.bytes.requested}, {"name_bytes", names.bytes.requested},
            {"references", references}, {"sources", visible},
            {"worlds", worlds.size()}, {"entries", entries}, {"cache_sources", cached},
            {"shared_sources", both}, {"unique_sources", sources.size()},
            {"cache_bytes", table.bytes.requested}, {"control_bytes", controls.bytes.requested},
            {"scratch_bytes", scratch.bytes.requested},
            {"local_bytes", copies.bytes.requested}, {"shared_backing", shared.bytes.requested},
            {"poses", poses.bytes.requested}, {"matrices", matrices.bytes.requested},
            {"bounds", bounds.bytes.requested}, {"selected_bytes", total.bytes.requested}};
  }
};
}
