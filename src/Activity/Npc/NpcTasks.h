#pragma once

#include "Activity/Npc/IUNpcTask.h"
#include <memory>
#include <vector>

namespace cutum
{

/// Builds the full modular task set (7 base survival/combat/social tasks +
/// role-specific scenario tasks).
std::vector<std::unique_ptr<IUNpcTask>> CreateDefaultNpcTasks();

} // namespace cutum
