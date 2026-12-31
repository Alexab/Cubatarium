#ifndef ECOLOGY_STATE_H
#define ECOLOGY_STATE_H

#include "Activity/CreatureActivityTypes.h"
#include "Activity/Helpers/ProgressWatch.h"
#include "Creatures/Ecology/PlantFood.h"
#include <optional>

namespace cutum
{

/// What one animal remembers about feeding.
struct EcologyState
{
  /// Eats until nearly full once it has started.
  bool feeding{false};
  std::optional<ForageSpot> spot;
  float searchSec{0.f};
  float chewSec{0.f};
  float walkSec{0.f};
  ProgressWatch walk;

  /// Until the next look for prey, and until the next hunt after a failed one.
  float lookSec{0.f};
  float restSec{0.f};
  float chaseSec{0.f};
  CreatureId prey{0};
  /// The prey is the pack's choice, not its own.
  bool joinedHunt{false};
  /// Whom it fights, kept apart from the prey: every action looks around on
  /// every tick and must not disturb what another one has chosen.
  CreatureId enemy{0};

  float trekSec{0.f};
  glm::vec3 trekDir{0.f};
  ProgressWatch trek;

  /// Whom it goes to after being fed by hand, and until the next look.
  CreatureId mate{0};
  float mateSec{0.f};
  /// A pet on its way to the owner.
  bool following{false};
};

} // namespace cutum

#endif
