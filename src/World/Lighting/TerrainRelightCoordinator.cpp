#include "World/Lighting/TerrainRelightCoordinator.h"

#include "World/Core/World.h"
#include "World/Lighting/TerrainRelightQueue.h"
#include "World/Persistence/WorldPersistence.h"

namespace cutum
{

UTerrainRelightQueue *UTerrainRelightCoordinator::Queue(
    UWorld &world) const noexcept
{
  UWorldPersistence *persistence = world.GetPersistenceService();
  return persistence ? &persistence->GetRelightQueue() : nullptr;
}

const UTerrainRelightQueue *UTerrainRelightCoordinator::Queue(
    const UWorld &world) const noexcept
{
  const UWorldPersistence *persistence = world.GetPersistenceService();
  return persistence ? &persistence->GetRelightQueue() : nullptr;
}

void UTerrainRelightCoordinator::Reset(UWorld &world) noexcept
{
  LitInstaller.Reset();
  AsyncDriver.Reset();
  if (UTerrainRelightQueue *queue = Queue(world))
  {
    queue->ResetFrameCounters();
  }
}

UTerrainRelightCoordinator &UWorld::GetRelightCoordinator() const
{
  if (!RelightCoordinator)
  {
    RelightCoordinator = std::make_unique<UTerrainRelightCoordinator>();
  }
  return *RelightCoordinator;
}

ULitApplyInstaller &UWorld::GetLitApplyInstaller()
{
  return GetRelightCoordinator().Installer();
}

UAsyncRelightDriver &UWorld::GetAsyncRelightDriver() const
{
  return GetRelightCoordinator().Driver();
}

} // namespace cutum
