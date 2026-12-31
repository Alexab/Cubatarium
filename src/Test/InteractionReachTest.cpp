// Stage 2 usability: one reach, measured from the eye, for every camera mode.
#include "World/Interaction/InteractionReach.h"

#include <cmath>
#include <iostream>
#include <limits>

using namespace cutum;

namespace
{
int Errors = 0;

void Check(bool ok, const char *message)
{
  if (!ok)
  {
    ++Errors;
    std::cerr << "interaction_reach_test: " << message << '\n';
  }
}

bool Near(float a, float b, float eps = 1e-3f) { return std::abs(a - b) <= eps; }

PlayerAimRay MakeRay(glm::vec3 origin, glm::vec3 target, glm::vec3 eye)
{
  PlayerAimRay ray;
  ray.Origin = origin;
  ray.Dir = glm::normalize(target - origin);
  ray.Eye = eye;
  return ray;
}
} // namespace

int main()
{
  const InteractionReachSettings s;
  Check(s.BlockReachSurvival == 5.f && s.BlockReachCreative == 6.f &&
            s.IsoBlockReach == 8.f && s.ToolReach == 4.5f &&
            s.GrabReach == 3.f,
        "defaults match the Stage 2 plan");

  Check(InteractionReach::BlockReach(s, WorldGameMode::Survival, false) == 5.f,
        "survival reach");
  Check(InteractionReach::BlockReach(s, WorldGameMode::Creative, false) == 6.f,
        "creative reach");
  Check(InteractionReach::BlockReach(s, WorldGameMode::Survival, true) == 8.f,
        "isometric reach");
  InteractionReachSettings far = s;
  far.BlockReachCreative = 16.f;
  Check(InteractionReach::BlockReach(far, WorldGameMode::Creative, true) == 16.f,
        "isometric never shortens a longer mode reach");
  Check(InteractionReach::ToolReach(s, WorldGameMode::Survival, false) == 4.5f,
        "tool reach in first person");
  Check(InteractionReach::ToolReach(s, WorldGameMode::Survival, true) == 8.f,
        "tool reach follows the isometric block reach");

  InteractionReachSettings bad;
  bad.BlockReachSurvival = std::numeric_limits<float>::quiet_NaN();
  bad.BlockReachCreative = 1000.f;
  bad.IsoBlockReach = 0.f;
  const InteractionReachSettings clean = InteractionReach::Sanitize(bad);
  Check(clean.BlockReachSurvival == 5.f, "NaN reach falls back to default");
  Check(clean.BlockReachCreative == InteractionReach::kMaxReach,
        "huge reach is clamped");
  Check(clean.IsoBlockReach == InteractionReach::kMinReach,
        "zero reach is clamped up");

  const glm::vec3 eye(0.f, 1.62f, 0.f);

  // First person: the ray starts at the eye, cast distance == reach.
  {
    const PlayerAimRay ray = MakeRay(eye, eye + glm::vec3(1, 0, 0), eye);
    float begin = -1.f, end = -1.f;
    Check(InteractionReach::AimRayReachInterval(ray, 5.f, begin, end) &&
              begin == 0.f && Near(end, 5.f),
          "first person interval is [0, reach]");
    Check(InteractionReach::IsAimHitInReach(ray, 4.99f, 5.f) &&
              !InteractionReach::IsAimHitInReach(ray, 5.1f, 5.f),
          "first person hit distance is the eye distance");
  }

  // F5: camera 4 blocks behind the eye along the view direction.
  {
    const glm::vec3 camera = eye - glm::vec3(4.f, 0.f, 0.f);
    const PlayerAimRay ray = MakeRay(camera, eye, eye);
    Check(Near(InteractionReach::AimRayCastDistance(ray, 5.f), 9.f, 2e-3f),
          "F5 casts 4 + reach along the camera ray");
    Check(InteractionReach::IsAimHitInReach(ray, 8.9f, 5.f) &&
              !InteractionReach::IsAimHitInReach(ray, 9.2f, 5.f),
          "F5 reach is measured from the eye, not the camera");
    const PlayerAimRay trimmed = InteractionReach::TrimBehindEye(ray);
    Check(Near(glm::dot(trimmed.Origin - eye, ray.Dir), -.35f),
          "F5 ray starts just behind the eye");
    const PlayerAimRay fp = MakeRay(eye, eye + glm::vec3(1, 0, 0), eye);
    Check(InteractionReach::TrimBehindEye(fp).Origin == fp.Origin,
          "trimming a first-person ray is a no-op");
  }

  // Isometric: camera 50 blocks away, looking down at the player.
  {
    const glm::vec3 camera = eye + glm::vec3(-30.f, 40.f, -30.f);
    const glm::vec3 ground_near(2.f, 0.f, 1.f);
    const PlayerAimRay ray = MakeRay(camera, ground_near, eye);
    const float t = glm::length(ground_near - camera);
    Check(InteractionReach::IsAimHitInReach(ray, t, 8.f),
          "iso cursor on the ground next to the player is in reach");
    const glm::vec3 ground_far(20.f, 0.f, 20.f);
    const PlayerAimRay far_ray = MakeRay(camera, ground_far, eye);
    Check(!InteractionReach::IsAimHitInReach(
              far_ray, glm::length(ground_far - camera), 8.f),
          "iso cursor 28 blocks away is out of reach (was ~70 before)");
    float begin = 0.f, end = 0.f;
    Check(InteractionReach::AimRayReachInterval(ray, 8.f, begin, end) &&
              begin > 40.f && end > begin && end - begin <= 16.f + 1e-3f,
          "iso interval is the chord of the reach sphere");
    const glm::vec3 sky_target = camera + glm::vec3(1.f, 0.f, 0.f);
    const PlayerAimRay away = MakeRay(camera, sky_target, eye);
    Check(InteractionReach::AimRayCastDistance(away, 8.f) == 0.f,
          "a ray that never passes near the player casts nothing");
  }

  // Degenerate input.
  {
    PlayerAimRay ray;
    ray.Dir = glm::vec3(0.f);
    float begin = 0.f, end = 0.f;
    Check(!InteractionReach::AimRayReachInterval(ray, 5.f, begin, end),
          "zero direction is rejected");
  }

  if (Errors == 0)
  {
    std::cout << "interaction_reach_test: OK" << std::endl;
  }
  return Errors == 0 ? 0 : 1;
}
