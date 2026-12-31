#ifndef HABITAT_ESCAPE_H
#define HABITAT_ESCAPE_H

#include "Activity/Helpers/ProgressWatch.h"
#include "Activity/IUCreatureActivitySink.h"
#include "Activity/IUWorldPerception.h"
#include <optional>

namespace cutum
{

struct HabitatEscapeState
{
  std::optional<glm::vec3> refuge;
  float searchSec{0.f};
  float hopSec{0.f};
  /// The bank ahead cannot be climbed: along it for a moment.
  ProgressWatch progress;
  float sidestepSec{0.f};
  glm::vec3 sidestepDir{0.f};
};

/// First concern of any creature: in the wrong element it makes for the
/// nearest place it can live. Returns false (and orders nothing) at home.
bool TryEscapeToHabitat(HabitatEscapeState &state,
                        const CreatureActivityView &view,
                        const CreatureBehaviorSnapshot &snapshot,
                        IUWorldPerception &perception,
                        IUCreatureActivitySink &sink, float dt);

} // namespace cutum

#endif
