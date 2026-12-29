#ifndef IU_DEATH_ACTIONS_H
#define IU_DEATH_ACTIONS_H

namespace cutum
{

class IUDeathActions
{
public:
  virtual ~IUDeathActions() = default;
  virtual void RespawnPlayerFromDeathScreen() = 0;
  virtual void SpectateFromDeathScreen() = 0;
  virtual void ScheduleReturnFromDeathScreen() = 0;
};

} // namespace cutum

#endif // IU_DEATH_ACTIONS_H
