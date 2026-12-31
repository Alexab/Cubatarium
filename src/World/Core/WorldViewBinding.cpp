#include "World/Core/WorldViewBinding.h"

#include "Creatures/Core/Creature.h"
#include "Creatures/Player/User.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/World.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/View/IUWorldCameraView.h"
#include <optional>

namespace cutum
{

namespace
{

void ApplyControlledLocomotion(UWorld &world, IUWorldCameraView &camera)
{
  const UCreature *controlled = world.GetControlledCreature();
  if (!controlled)
  {
    return;
  }
  if (const CreatureDefinition *def =
          world.GetCreatureDefinition(controlled->GetTypeId()))
  {
    world.ApplyLocomotionDefinitionToCamera(camera, *def);
  }
}

} // namespace

std::string UWorldViewBinding::ResolveUserName(
    const UWorld &world, const std::shared_ptr<UUser> &user)
{
  for (const auto &entry : world.Users)
  {
    if (entry.second == user)
    {
      return entry.first;
    }
  }
  return world.CurrentUserName;
}

UWorldViewBinding::UWorldViewBinding(std::shared_ptr<UViewEngine> engine)
    : Engine_(std::move(engine)), Provider_(AsViewCameraProvider(Engine_))
{
}

std::shared_ptr<IUWorldCameraView>
UWorldViewBinding::GetUserCameraView(const UWorld &world,
                                     const std::string &userName) const
{
  if (!Provider_)
  {
    return nullptr;
  }
  const auto user = const_cast<UWorld &>(world).GetUser(userName);
  return user ? Provider_->GetCameraView(user->GetViewId()) : nullptr;
}

std::shared_ptr<IUWorldCameraView>
UWorldViewBinding::GetCurrentCameraView(UWorld &world) const
{
  return GetUserCameraView(world, world.CurrentUserName);
}

std::shared_ptr<IUWorldCameraView>
UWorldViewBinding::GetCurrentCameraView(const UWorld &world) const
{
  return GetUserCameraView(world, world.CurrentUserName);
}

std::shared_ptr<UCamera>
UWorldViewBinding::GetUserCamera(const UWorld &world,
                                 const std::string &userName) const
{
  if (!Provider_)
  {
    return nullptr;
  }
  const auto user = const_cast<UWorld &>(world).GetUser(userName);
  return user ? Provider_->GetConcreteCamera(user->GetViewId()) : nullptr;
}

std::shared_ptr<UCamera>
UWorldViewBinding::GetCurrentUserCamera(UWorld &world) const
{
  return GetUserCamera(world, world.CurrentUserName);
}

std::shared_ptr<UCamera>
UWorldViewBinding::GetCurrentUserCamera(const UWorld &world) const
{
  return GetUserCamera(world, world.CurrentUserName);
}

void UWorldViewBinding::ApplySpawnToCamera(UWorld &world)
{
  glm::vec3 spawn = world.SpawnPoint;
  const auto camera = GetCurrentCameraView(world);
  const PlayerCapsule cap =
      camera ? camera->GetPlayerCapsule() : PlayerCapsule::Standing();
  world.DepenetrateEye(spawn, cap, world.GetMovementCollisionSkipId());
  world.SpawnPoint = spawn;

  if (auto user = world.GetCurrentUser())
  {
    user->SetPosition(world.SpawnPoint);
    user->SetCameraOrientation(-90.0f, 0.0f);
  }
  if (camera)
  {
    camera->SetPositionFromWorld(world.SpawnPoint);
    camera->SetOrientation(-90.0f, 0.0f);
    camera->ApplyWorldViewSettings(world.GetViewSettings());
    ApplyControlledLocomotion(world, *camera);
    return;
  }
  if (auto active = Provider_ ? Provider_->GetActiveCameraView() : nullptr)
  {
    active->SetPositionFromWorld(world.SpawnPoint);
    active->SetOrientation(-90.0f, 0.0f);
    active->ApplyWorldViewSettings(world.GetViewSettings());
  }
}

void UWorldViewBinding::ApplyUserToCamera(UWorld &world,
                                          const std::shared_ptr<UUser> &user)
{
  if (!user)
  {
    return;
  }
  world.SanitizeUserPosition(user);
  const std::string userName = ResolveUserName(world, user);
  if (auto camera = GetUserCameraView(world, userName))
  {
    camera->SetPositionFromWorld(user->GetPosition());
    camera->SetOrientation(user->GetCameraYaw(), user->GetCameraPitch());
    camera->ApplyWorldViewSettings(world.GetViewSettings());
    ApplyControlledLocomotion(world, *camera);
  }
}

void UWorldViewBinding::WarmupVisibleListAtCamera(UWorld &world)
{
  if (const auto camera = GetCurrentCameraView(world))
  {
    const glm::mat4 vp = camera->GetProjection() * camera->GetViewMatrix();
    world.MeshService->WarmupVisibleListFromViewProj(
        vp, camera->GetRenderPosition());
  }
}

void UWorldViewBinding::EnsurePlayerOnGround(UWorld &world)
{
  auto user = world.GetCurrentUser();
  if (!user || !world.BlockRegistry)
  {
    return;
  }
  const std::string userName = ResolveUserName(world, user);
  auto camera = GetUserCameraView(world, userName);
  if (!camera)
  {
    return;
  }
  const PlayerCapsule cap = camera->GetPlayerCapsule();
  glm::vec3 pos = user->GetPosition();
  if (world.IsReasonablePlayerPosition(pos))
  {
    const auto collision = world.Collision.QueryKnownBlockCollisionVolume(
        CollisionVolumeFromEye(pos, cap));
    if (!collision.has_value())
    {
      return;
    }
    if (!*collision)
    {
      camera->SetPositionFromWorld(pos);
      camera->ResetVerticalPhysics();
      return;
    }
  }
  const glm::ivec3 column = WorldPosToBlock(pos);
  int x = column.x;
  int z = column.z;
  std::optional<int> topY = world.FindHighestSolidY(x, z);
  if (!topY)
  {
    const glm::ivec3 userGround(FloorDiv(column.x, CHUNK_SIZE), 0,
                                FloorDiv(column.z, CHUNK_SIZE));
    if (!world.IsTerrainColumnCompleteFast(userGround))
    {
      return;
    }
    const glm::ivec3 spawnColumn = WorldPosToBlock(world.SpawnPoint);
    x = spawnColumn.x;
    z = spawnColumn.z;
    topY = world.FindHighestSolidY(x, z);
  }
  if (!topY)
  {
    ApplySpawnToCamera(world);
    if (auto cam = GetUserCameraView(world, userName))
    {
      cam->ResetVerticalPhysics();
    }
    return;
  }
  pos = BlockCenter(glm::ivec3(x, *topY, z));
  pos.y = BlockTopY(*topY) + cap.eyeHeight;
  world.DepenetrateEye(pos, cap, world.GetMovementCollisionSkipId());
  user->SetPosition(pos);
  camera->SetPositionFromWorld(pos);
  camera->ResetVerticalPhysics();
}

void UWorldViewBinding::ResetCurrentCameraVerticalPhysics(UWorld &world)
{
  if (auto camera = GetCurrentCameraView(world))
  {
    camera->ResetVerticalPhysics();
  }
}

size_t UWorldViewBinding::CreateUserCamera(const glm::vec3 &spawnEye)
{
  return Provider_ ? Provider_->CreateUserCameraAt(spawnEye) : 0;
}

void UWorldViewBinding::SetActiveCamera(size_t viewId)
{
  if (Provider_)
  {
    Provider_->SetActiveCamera(viewId);
  }
}

PlayerCapsule
UWorldViewBinding::ResolvePlacementCapsule(const UWorld &world) const
{
  const auto camera = GetCurrentCameraView(world);
  return camera ? camera->GetPlayerCapsule() : PlayerCapsule::Standing();
}

bool UWorldViewBinding::TryGetCurrentCameraPose(const UWorld &world,
                                                glm::vec3 &position,
                                                glm::vec3 &front)
{
  const auto camera = world.GetCurrentCameraView();
  if (!camera)
  {
    return false;
  }
  position = camera->GetPosition();
  front = camera->GetFront();
  return true;
}

bool UWorldViewBinding::TryGetCurrentViewRay(const UWorld &world,
                                             glm::vec3 &position,
                                             glm::vec3 &front) const
{
  const auto camera = GetCurrentCameraView(world);
  return camera && camera->TryGetCenterViewRay(position, front);
}

void UWorldViewBinding::RefreshIntersectionFromCurrentView(UWorld &world)
{
  glm::vec3 position;
  glm::vec3 front;
  if (TryGetCurrentViewRay(world, position, front))
  {
    world.UpdateIntersection(position, front);
  }
}

std::shared_ptr<IUViewCameraProvider> UWorld::GetViewCameraProvider() const { return ViewBinding ? ViewBinding->GetProvider() : nullptr; }
std::shared_ptr<IUWorldCameraView> UWorld::GetUserCameraView(const std::string &name) { return ViewBinding ? ViewBinding->GetUserCameraView(*this, name) : nullptr; }
std::shared_ptr<IUWorldCameraView> UWorld::GetCurrentCameraView() { return ViewBinding ? ViewBinding->GetCurrentCameraView(*this) : nullptr; }
std::shared_ptr<IUWorldCameraView> UWorld::GetCurrentCameraView() const { return ViewBinding ? ViewBinding->GetCurrentCameraView(*this) : nullptr; }
std::shared_ptr<UViewEngine> UWorld::GetViewEngine() const { return ViewBinding ? ViewBinding->GetEngine() : nullptr; }
std::shared_ptr<UCamera> UWorld::GetUserCamera(const std::string &name) { return ViewBinding ? ViewBinding->GetUserCamera(*this, name) : nullptr; }
std::shared_ptr<UCamera> UWorld::GetCurrentUserCamera() { return ViewBinding ? ViewBinding->GetCurrentUserCamera(*this) : nullptr; }
std::shared_ptr<UCamera> UWorld::GetCurrentUserCamera() const { return ViewBinding ? ViewBinding->GetCurrentUserCamera(*this) : nullptr; }
void UWorld::ApplySpawnToCamera() { if (ViewBinding) ViewBinding->ApplySpawnToCamera(*this); }
void UWorld::ApplyUserToCamera(const std::shared_ptr<UUser> &user) { if (ViewBinding) ViewBinding->ApplyUserToCamera(*this, user); }
void UWorld::WarmupVisibleListAtCamera() { if (ViewBinding) ViewBinding->WarmupVisibleListAtCamera(*this); }
void UWorld::EnsurePlayerOnGround() { if (ViewBinding) ViewBinding->EnsurePlayerOnGround(*this); }

} // namespace cutum
