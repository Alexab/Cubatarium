#pragma once

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>

namespace cutum
{
class UBlockWorld;

/// Borrowed scalar observation of one real installed section calculation.
/// No field, result, catalog or worker owner escapes through this record.
struct LightPublicationWitness
{
  glm::ivec3 Section{0};
  uint64_t JobId{}, BuilderEpoch{}, WorkWorldEpoch{}, WorkGeneration{};
  uint64_t Incarnation{}, Revision{}, SkyRevision{}, BlockRevision{};
  uint64_t InteriorHash{}, PaddedHash{};
  size_t ReadSetCount{};
  int UnknownInputs{};
  unsigned IncludedDomains{}, InstalledDomains{}, PaddedInstalledDomains{};
  unsigned PriorRecordedDomains{}, RecordedDomains{};
  bool ResidentGeometry{}, InputsComplete{}, ContentCertificate{}, WasReady{};
};

/// Optional owner-thread observation/control used by an isolated recovery QA.
/// The normal path has no observer and retains its ordinary publication rules.
struct LightPublicationObservation
{
  const UBlockWorld *World{};
  glm::ivec3 Section{0};
  void *Owner{};
  bool (*Defer)(void *, const LightPublicationWitness &){};
  void (*Recorded)(void *, const LightPublicationWitness &){};
};

class ULightPublicationObservationScope
{
public:
  explicit ULightPublicationObservationScope(LightPublicationObservation *value) noexcept
      : Previous(Current) { Current = value; }
  ~ULightPublicationObservationScope() { Current = Previous; }
  ULightPublicationObservationScope(const ULightPublicationObservationScope &) = delete;
  ULightPublicationObservationScope &operator=(const ULightPublicationObservationScope &) = delete;
  static inline thread_local LightPublicationObservation *Current{};
private:
  LightPublicationObservation *Previous;
};
} // namespace cutum
