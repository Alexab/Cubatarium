#pragma once

#include "Creatures/Core/Creature.h"
#include "Creatures/Locomotion/CreatureLocomotionController.h"
#include "Render/Camera/Camera.h"
#include "World/Core/World.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace cutum
{
// A separate flight-sim control. Only the saved test world supplies the
// starting pose. The QA actor moves through the ordinary NPC motor.
class FlightMountSupportProbe
{
public:
  void Tick(UWorld &world, int frame)
  {
    const char *path = std::getenv("CUBA_FLIGHT_QA_MOUNT_SUPPORT");
    if (!path || !*path || frame > 240)
      return;
    auto camera = world.GetCurrentUserCamera();
    const auto *player = world.GetControlledCreature();
    if (!camera || !player)
      throw std::runtime_error("Mount support fixture has no player camera");
    if (frame == 1)
    {
      const auto world_path = std::filesystem::absolute(world.GetWorldFolderPath()).lexically_normal();
      const auto world_name = world_path.filename().string();
      std::ifstream input(world_path / "flight_mount_support.json");
      nlohmann::json fixture;
      if (world_name.rfind("EngineSmoke_", 0) != 0 || !input)
        throw std::runtime_error("Mount support fixture requires an isolated smoke world");
      input >> fixture;
      if (fixture.at("schema") != "flight-mount-support-fixture.v1" ||
          fixture.at("world") != world_name)
        throw std::runtime_error("Mount support fixture identity mismatch");
      const auto eye = camera->GetPosition();
      camera->ResetAllKeyStatus();
      camera->SetFreeMove(fixture.at("flying").get<bool>());
      const auto origin = glm::vec3(eye.x, fixture.at("floor").get<float>(), eye.z);
      Mount_ = world.SpawnCreature("warthog", origin, "", CreatureSpawnSource::Qa);
      world.SyncPhysicalCreatureIndex();
      if (!Mount_)
        throw std::runtime_error("Mount support fixture could not spawn its actor");
      Output_.open(path);
    }
    const auto *mount = world.GetCreature(Mount_);
    if (!mount || !Output_)
      throw std::runtime_error("Mount support fixture lost its actor or output");
    const auto eye = camera->GetPosition();
    const auto body = player->GetBodyOrigin();
    const auto position = mount->GetBodyOrigin();
    const auto candidate = world.FindMountCreatureUnder(
        body, player->GetCollisionVolume().halfExtents, player->GetId());
    const nlohmann::json row = {
        {"schema", "flight-mount-support-native.v1"}, {"frame", frame},
        {"flying", camera->GetFreeMove()}, {"eye", {eye.x, eye.y, eye.z}},
        {"body", {body.x, body.y, body.z}},
        {"mount_position", {position.x, position.y, position.z}},
        {"mount", Mount_}, {"candidate", candidate ? candidate->first : 0},
        {"support", camera->GetLocomotionController().GetMountSupportId()},
        {"external", camera->GetExternalPositionAssignmentCount()},
        {"rider_carry", camera->GetRiderCarryPositionAssignmentCount()}};
    Output_ << row.dump() << '\n';
    if (!Output_)
      throw std::runtime_error("Mount support fixture could not write its observation");
  }

private:
  CreatureId Mount_{0};
  std::ofstream Output_;
};
} // namespace cutum
