#ifndef CREATURE_EXPOSURE_SYSTEM_H
#define CREATURE_EXPOSURE_SYSTEM_H

namespace cutum
{

class UWorld;

struct CreatureExposureSystem
{
  /// Once a second per creature, in every game mode, carried ones included.
  /// Players and the bot have their own breath rules (CreatureVitalsSystem).
  static void Tick(UWorld &world, float dt);
};

} // namespace cutum

#endif
