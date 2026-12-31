#pragma once

#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "World/Core/BlockWorld.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/LightPublicationObservation.h"
#include "World/Lighting/RelightResultInstall.h"
#include <iostream>

namespace cutum::selected_light_publication_fixture
{
template<class Check>
void Run(UBlockRegistry &registry, const UBlockDefinitionStorage *definitions,
         BlockId solid, Check check)
{
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock({4,4,4}, solid);
  world.SetBlock({20,4,4}, solid);
  RelightJobSpec spec;
  spec.job_id = 77;
  spec.min_world_y = 0;
  spec.max_world_y = 31;
  auto snapshot = UChunkRelightSnapshot::CaptureSections(world, spec, {{0,0,0},{1,0,0}});
  const auto first = snapshot.Compute(registry);
  check(first.inputs_complete && first.chunks.size() == 2,
        "selected hold starts from a real complete two-section calculation");
  for (const auto &output : first.chunks) InstallComputedLight(world, output, true, true);
  struct State
  {
    bool Hold{true};
    size_t Seen{}, Recorded{};
    LightPublicationWitness Held, Fresh;
  } state;
  LightPublicationObservation observation;
  observation.World = &world;
  observation.Section = {0,0,0};
  observation.Owner = &state;
  observation.Defer = [](void *raw, const LightPublicationWitness &w) {
    auto &s = *static_cast<State *>(raw);
    ++s.Seen;
    if (s.Hold) s.Held = w;
    return s.Hold;
  };
  observation.Recorded = [](void *raw, const LightPublicationWitness &w) {
    auto &s = *static_cast<State *>(raw);
    ++s.Recorded;
    s.Fresh = w;
  };
  const auto *prior = ULightPublicationObservationScope::Current;
  uint64_t incarnation{};
  {
    ULightPublicationObservationScope scope(&observation);
    check(world.RecordLightCalculation(first, registry.GetDefinitionsCatalogSnapshot()) == 1,
          "target proof is deferred while the other real section publishes normally");
    const auto pending = world.SampleSceneLight({4,5,4});
    check(state.Seen == 1 && state.Recorded == 0 && !pending.IsReady() &&
              pending.state == SceneLightState::Transient && !pending.packed,
          "held installed field stays typed Transient without a fabricated packed value");
    check(state.Held.JobId == 77 && state.Held.ResidentGeometry && state.Held.InputsComplete &&
              state.Held.ContentCertificate && state.Held.IncludedDomains == 3 &&
              state.Held.InstalledDomains == 3 && state.Held.PaddedInstalledDomains == 3 &&
              state.Held.RecordedDomains == 0 && !state.Held.WasReady,
          "borrowed hold witness qualifies the real installed complete source result");
    check(!world.GetRecordedLightInputContext({0,0,0}, LightDomain::Sky) &&
              !world.GetRecordedLightInputContext({0,0,0}, LightDomain::Block) &&
              world.SampleSceneLight({20,5,4}).IsReady(),
          "holding one target retains no input receipt and does not withhold the other field");
    incarnation = pending.field_incarnation;
    const auto revision = state.Held.Revision;
    state.Hold = false;
    spec.job_id = 78;
    const auto fresh = UChunkRelightSnapshot::CaptureSections(world, spec, {{0,0,0}}).Compute(registry);
    check(fresh.inputs_complete && fresh.job_id == 78 && fresh.chunks.size() == 1,
          "release is followed by a fresh real calculation, not a saved certificate");
    InstallComputedLight(world, fresh.chunks.front(), true, true);
    check(world.RecordLightCalculation(fresh, registry.GetDefinitionsCatalogSnapshot()) == 1,
          "fresh installed calculation publishes through the ordinary entry point");
    const auto current = world.SampleSceneLight({4,5,4});
    check(current.IsReady() && current.state == SceneLightState::Computed &&
              current.field_incarnation == incarnation && *current.packed == 15 &&
              state.Recorded == 1 && state.Fresh.JobId == 78 &&
              state.Fresh.RecordedDomains == 3 && state.Fresh.InstalledDomains == 3 &&
              state.Fresh.PaddedInstalledDomains == 3 && state.Fresh.Revision == revision,
          "same-byte fresh recovery certifies the same field without requiring a revision increment");
    {
      ULightPublicationObservationScope nested(nullptr);
      check(ULightPublicationObservationScope::Current == nullptr,
            "nested disabled observation leaves the normal path accessible");
    }
    check(ULightPublicationObservationScope::Current == &observation,
          "nested borrowed scope restores the preceding target observer");
  }
  check(ULightPublicationObservationScope::Current == prior,
        "completed observation restores TLS without retaining a world or result owner");
  std::cout << "selected_light_publication_hold target_transient=1 other_current=1 "
               "fresh_job=78 same_incarnation=1 same_byte_revision=1 borrowed_restore=1 PASS\n";
}
} // namespace cutum::selected_light_publication_fixture
