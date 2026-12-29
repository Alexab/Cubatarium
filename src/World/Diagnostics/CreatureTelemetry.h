#pragma once

#include <cstdint>
#include <string>

namespace cutum
{

struct CreatureTelemetry
{
  double CreatureTickMs{0.0};
  /// CreatureTick split (appended so existing offsets stay stable).
  double EnvironmentTickMs{0.0};
  double NpcIntentExecuteMs{0.0};
  double ControlledInfluenceMs{0.0};
  double VitalsTickMs{0.0};
  double StatusEffectsTickMs{0.0};
  int CreaturesTotal{0};
  int CreaturesAiTicked{0};
  int WorldCreaturesSkipped{0};
  double WorldAiAfterPlayerMs{0.0};
  int CreaturesAiBudget{0};
  int CreaturesAiDeferred{0};
};

} // namespace cutum
