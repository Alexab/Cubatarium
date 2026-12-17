#pragma once

#include "Blocks/BlockRegistry.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/World.h"
#include "World/Lighting/LightPublicationObservation.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include <algorithm>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>

namespace cutum
{
/// One opt-in experiment. All retained calculation observations are scalars.
class NativeSelectedLightRecovery
{
public:
  using Json = nlohmann::json;
  LightPublicationObservation Publication;

  NativeSelectedLightRecovery(UWorld &world, glm::ivec3 cell, std::string expected_world)
      : World(world), ExpectedWorld(std::move(expected_world))
  {
    Publication.World = &world.GetBlockWorld();
    Publication.Section = UChunkManager::WorldToChunk(cell);
    Publication.Owner = this;
    Publication.Defer = [](void *owner, const LightPublicationWitness &w) {
      return static_cast<NativeSelectedLightRecovery *>(owner)->Before(w);
    };
    Publication.Recorded = [](void *owner, const LightPublicationWitness &w) {
      static_cast<NativeSelectedLightRecovery *>(owner)->After(w);
    };
  }

  void BeginFrame(uint64_t render_frame) { RenderFrame = render_frame; }
  bool IsReleased() const { return Released; }
  bool HasHeldCompleteCalculation() const { return FirstComplete.has_value(); }
  bool HasFreshPublication() const { return Fresh.has_value(); }
  const char *Failure() const { return Refusal; }
  void Stop() { Publication.World = nullptr; }

  void ReleaseAfterPending()
  {
    if (Released) return;
    Released = true;
    Release = Frame();
    Release["last_assigned_job_id"] = World.GetLastAssignedAsyncRelightJobIdForObservation();
    ReleaseJob = World.GetLastAssignedAsyncRelightJobIdForObservation();
    if (!FirstComplete || !Incarnation)
      Fail("Pending optical observation lacks a held complete installed target calculation");
  }

  Json Serialize() const
  {
    return {{"schema", "selected-light-causal-publication.v1"},
      {"expected_world", ExpectedWorld},
      {"section", {Publication.Section.x, Publication.Section.y, Publication.Section.z}},
      {"field_incarnation", Incarnation}, {"bound_world_epoch", BoundEpoch},
      {"released", Released}, {"stopped", Publication.World == nullptr},
      {"refusal", Refusal ? Json(Refusal) : Json{}},
      {"attempts", Attempts}, {"held_attempts", Held}, {"pre_release_held", PreReleaseHeld},
      {"after_release_deferred", AfterReleaseDeferred}, {"recorded_attempts", Recorded},
      {"first_held", First ? *First : Json{}},
      {"first_complete_held", FirstComplete ? *FirstComplete : Json{}},
      {"last_held", Last ? *Last : Json{}}, {"release", Release},
      {"first_fresh_recorded", Fresh ? *Fresh : Json{}},
      {"fresh_post_release_job", Fresh.has_value()},
      {"retained_worker_results", 0}, {"inline_bytes", sizeof(*this)}};
  }

private:
  Json Frame() const
  {
    return {{"world_epoch", World.GetMeshService().GetCache().GetCaptureStore().WorldEpoch()},
      {"streaming_frame_epoch", World.GetStreamingFrameEpoch()},
      {"rendered_frame_sequence", RenderFrame}};
  }

  Json Packet(const LightPublicationWitness &w) const
  {
    auto out = Frame();
    out.update({{"job_id", w.JobId}, {"builder_epoch", w.BuilderEpoch},
      {"work_world_epoch", w.WorkWorldEpoch}, {"work_generation", w.WorkGeneration},
      {"field_incarnation", w.Incarnation}, {"field_revision", w.Revision},
      {"sky_revision", w.SkyRevision}, {"block_revision", w.BlockRevision},
      {"included_domains", w.IncludedDomains}, {"installed_domains", w.InstalledDomains},
      {"padded_installed_domains", w.PaddedInstalledDomains},
      {"prior_recorded_domains", w.PriorRecordedDomains}, {"recorded_domains", w.RecordedDomains},
      {"resident_geometry", w.ResidentGeometry}, {"inputs_complete", w.InputsComplete},
      {"content_certificate", w.ContentCertificate}, {"was_ready", w.WasReady},
      {"read_set_count", w.ReadSetCount}, {"unknown_inputs", w.UnknownInputs},
      {"interior_hash", w.InteriorHash}, {"padded_hash", w.PaddedHash}});
    return out;
  }

  static bool Complete(const LightPublicationWitness &w)
  {
    return w.ResidentGeometry && w.InputsComplete && w.ContentCertificate &&
           w.UnknownInputs == 0 && w.IncludedDomains == 3 &&
           w.InstalledDomains == 3 && w.PaddedInstalledDomains == 3;
  }

  void Fail(const char *reason)
  {
    if (!Refusal) Refusal = reason;
    Stop(); // Normal publication resumes even on an unqualified QA case.
  }

  bool Before(const LightPublicationWitness &w)
  {
    ++Attempts;
    if (World.GetWorldName() != ExpectedWorld)
    {
      Fail("Selected publication belongs to a different world");
      return false;
    }
    const auto epoch = World.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    if (Incarnation && (w.Incarnation != Incarnation || epoch != BoundEpoch))
    {
      Fail("Selected target incarnation or world epoch changed");
      return false;
    }
    if (!Incarnation && w.ResidentGeometry)
    {
      if (w.WasReady)
      {
        Fail("The selected target was already authoritative before the hold");
        return false;
      }
      Incarnation = w.Incarnation;
      BoundEpoch = epoch;
    }
    const bool defer = !Released || w.JobId == 0 || w.JobId <= ReleaseJob || !Complete(w);
    if (defer)
    {
      ++Held;
      if (!Released) ++PreReleaseHeld;
      else ++AfterReleaseDeferred;
      auto value = Packet(w);
      if (!First) First = value;
      if (!Released && Complete(w) && !FirstComplete) FirstComplete = value;
      Last = std::move(value);
    }
    return defer;
  }

  void After(const LightPublicationWitness &w)
  {
    ++Recorded;
    if (!Released || !Complete(w) || w.RecordedDomains != 3 || w.JobId <= ReleaseJob ||
        w.Incarnation != Incarnation ||
        !World.GetBlockWorld().HasCompleteLightSamplingCalculation(
            Publication.Section, World.GetBlockRegistry().GetDefinitionsCatalogSnapshot()))
    {
      Fail("The selected recorded calculation lacks the fresh released physical proof");
      return;
    }
    if (!Fresh) Fresh = Packet(w);
  }

  UWorld &World;
  std::string ExpectedWorld;
  uint64_t RenderFrame{}, Incarnation{}, BoundEpoch{}, ReleaseJob{};
  size_t Attempts{}, Held{}, PreReleaseHeld{}, AfterReleaseDeferred{}, Recorded{};
  bool Released{};
  const char *Refusal{};
  std::optional<Json> First, FirstComplete, Last, Fresh;
  Json Release;
};
} // namespace cutum
