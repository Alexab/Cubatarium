#ifndef WORLD_AUDIO_BRIDGE_H
#define WORLD_AUDIO_BRIDGE_H

#include "Audio/WorldEmitterScan.h"
#include <glm/glm.hpp>

namespace cutum
{

class UWorld;

/// Bridges world camera, nearby fluid/fire emitters, and throttled biome/weather
/// ambience snapshots into UAudioApi (extracted from UApplication).
class UWorldAudioBridge
{
public:
  void Update(UWorld *world, double dt, bool inGame);
  void Reset() noexcept;

private:
  void StepEmitters(UWorld &world, const glm::vec3 &ear);
  void PublishAmbience(UWorld &world, bool inGame) const;

  double AmbienceCooldown{0.0};
  UWorldEmitterScan Emitters;
  const UWorld *EmitterWorld{nullptr};
};

} // namespace cutum

#endif // WORLD_AUDIO_BRIDGE_H
