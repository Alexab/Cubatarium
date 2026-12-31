#include "Commands/WorldCommands.h"

#include "Commands/WorldCommandModules.h"

namespace cutum
{

void RegisterWorldCommands(UGameSession &session, UCommandRegistry &registry)
{
  RegisterWorldGenCommands(session, registry);
  RegisterInventoryCommands(session, registry);
  RegisterEnvironmentCommands(session, registry);
  RegisterCreatureCommands(session, registry);
}

} // namespace cutum
